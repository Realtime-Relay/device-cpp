#ifndef RELAY_TRANSPORT_H
#define RELAY_TRANSPORT_H

#include <string.h>
#include <stdio.h>
#include <esp_log.h>
#include "relay/types.h"
#include "espidf_nats.h"
#include "cJSON.h"
#include "relay/internal/offline_buffer.h"
#include "relay/internal/subject_builder.h"
#include "relay/internal/jwt_parser.h"
#include "relay/internal/msgpack.h"

#define RELAY_LOG_TAG "relay-sdk"

class RelayTransport {
public:
    RelayTransport() :
        nats_(nullptr),
        connected_(false),
        has_connected_once_(false),
        schema_loaded_(false),
        reconnect_last_attempt_(0),
        reconnect_fn_(nullptr),
        status_cb_count_(0) {
        memset(org_id_, 0, sizeof(org_id_));
        memset(device_id_, 0, sizeof(device_id_));
        memset(env_, 0, sizeof(env_));

        memset(&schema_, 0, sizeof(schema_));
        memset(status_callbacks_, 0, sizeof(status_callbacks_));
    }

    typedef relay_err_t (*reconnect_fn_t)();

    void set_nats(NATS* nats) { nats_ = nats; }
    void set_reconnect_fn(reconnect_fn_t fn) { reconnect_fn_ = fn; }

    relay_err_t connect(const relay_device_config_t& config) {
        if (!config.api_key || !config.secret) {
            return RELAY_ERR_INVALID_CONFIG;
        }

        // Parse JWT to extract org_id, device_id, env
        relay_err_t err = relay::internal::parse_jwt(
            config.api_key,
            org_id_, sizeof(org_id_),
            device_id_, sizeof(device_id_),
            env_, sizeof(env_));

        if (err != RELAY_OK) {
            RELAY_LOGE(RELAY_LOG_TAG, "Failed to parse JWT");
            return RELAY_ERR_INVALID_CONFIG;
        }

        // Override env based on mode
        if (config.mode == RELAY_MODE_TEST) {
            strncpy(env_, "test", sizeof(env_) - 1);
        }

        RELAY_LOGI(RELAY_LOG_TAG, "Org: %s, Device: %.12s..., Env: %s",
                 org_id_, device_id_, env_);

        if (!nats_) return RELAY_ERR_CONNECT_FAILED;

        s_instance_ = this;

        if (!nats_->connect()) {
            RELAY_LOGE(RELAY_LOG_TAG, "NATS connection failed");
            return RELAY_ERR_CONNECT_FAILED;
        }

        connected_ = true;
        has_connected_once_ = true;
        emit_status(RELAY_STATUS_CONNECTED);

        // Fetch schema (non-fatal)
        fetch_schema();

        return RELAY_OK;
    }

    relay_err_t disconnect() {
        if (nats_) {
            nats_->disconnect();
        }
        connected_ = false;
        offline_buffer_.clear();
        emit_status(RELAY_STATUS_DISCONNECTED);
        return RELAY_OK;
    }

    void process() {
        if (nats_) {
            nats_->process();

            // Poll the actual transport state
            bool nats_connected = nats_->connected && nats_->is_transport_connected();

            if (!nats_connected && connected_) {
                // Just lost connection
                connected_ = false;
                nats_->connected = false;
                emit_status(RELAY_STATUS_DISCONNECTED);
                emit_status(RELAY_STATUS_RECONNECTING);
                reconnect_last_attempt_ = millis();
            } else if (!nats_connected && !connected_ && has_connected_once_) {
                // Disconnected — try to reconnect periodically
                unsigned long now = millis();
                if (now - reconnect_last_attempt_ >= RELAY_RECONNECT_INTERVAL_MS) {
                    reconnect_last_attempt_ = now;
                    RELAY_LOGI(RELAY_LOG_TAG, "Attempting reconnect...");
                    if (reconnect_fn_ && reconnect_fn_() == RELAY_OK) {
                        connected_ = true;
                        emit_status(RELAY_STATUS_RECONNECTED);
                        flush_offline_buffer();
                    }
                }
            } else if (nats_connected && !connected_ && has_connected_once_) {
                // Reconnected (detected via transport)
                connected_ = true;
                emit_status(RELAY_STATUS_RECONNECTED);
                flush_offline_buffer();
            }
        }
    }

    static unsigned long millis() {
        return (unsigned long)(xTaskGetTickCount() * portTICK_PERIOD_MS);
    }

    // Publish string payload via JetStream. Buffers if offline.
    relay_err_t publish(const char* subject, const char* payload) {
        size_t len = payload ? strlen(payload) : 0;

        RELAY_LOGI(RELAY_LOG_TAG, "PUB [JS] %s (%zu bytes)", subject, len);

        if (!connected_) {
            relay_err_t err = offline_buffer_.push(subject, payload, len);
            if (err == RELAY_ERR_BUFFER_FULL) {
                RELAY_LOGW(RELAY_LOG_TAG, "Offline buffer full, oldest dropped");
            }
            return RELAY_ERR_BUFFERED;
        }

        if (nats_) {
            nats_->jetstream_publish(subject, payload,
                [](NATS::msg msg) {
                    RELAY_LOGI("relay-ack", "JS ACK: %.*s", msg.size, msg.data);
                },
                []() {
                    RELAY_LOGE("relay-ack", "JS ACK TIMEOUT");
                },
                5000
            );
            return RELAY_OK;
        }
        return RELAY_ERR_NOT_CONNECTED;
    }

    // Publish binary payload (msgpack) via JetStream. Buffers if offline.
    relay_err_t publish_binary(const char* subject, const uint8_t* data, size_t len) {
        RELAY_LOGI(RELAY_LOG_TAG, "PUB [JS] %s (%zu bytes, msgpack)", subject, len);

        if (!connected_) {
            relay_err_t err = offline_buffer_.push(subject, (const char*)data, len);
            if (err == RELAY_ERR_BUFFER_FULL) {
                RELAY_LOGW(RELAY_LOG_TAG, "Offline buffer full, oldest dropped");
            }
            return RELAY_ERR_BUFFERED;
        }

        if (nats_) {
            nats_->jetstream_publish_binary(subject, data, len,
                [](NATS::msg msg) {
                    RELAY_LOGI("relay-ack", "JS ACK: %.*s", msg.size, msg.data);
                },
                []() {
                    RELAY_LOGE("relay-ack", "JS ACK TIMEOUT (binary)");
                },
                5000
            );
            return RELAY_OK;
        }
        return RELAY_ERR_NOT_CONNECTED;
    }

    // Core NATS request/reply (callback-based)
    relay_err_t request(const char* subject, const char* payload,
                        sub_cb callback, uint32_t timeout_ms = RELAY_REQUEST_TIMEOUT_MS) {
        if (!connected_ || !nats_) return RELAY_ERR_NOT_CONNECTED;
        RELAY_LOGI(RELAY_LOG_TAG, "REQ %s", subject);
        nats_->request(subject, payload, callback);
        return RELAY_OK;
    }

    // Core NATS subscribe
    int subscribe(const char* subject, sub_cb callback) {
        if (!nats_) return -1;
        RELAY_LOGI(RELAY_LOG_TAG, "SUB %s", subject);
        return nats_->subscribe(subject, callback);
    }

    void on_status(relay_status_cb_t callback) {
        if (status_cb_count_ < RELAY_MAX_STATUS_LISTENERS) {
            status_callbacks_[status_cb_count_++] = callback;
        }
    }

    bool is_connected() const { return connected_; }
    const char* get_org_id() const { return org_id_; }
    const char* get_device_id() const { return device_id_; }
    const char* get_env() const { return env_; }
    const relay_schema_t* get_schema() const { return schema_loaded_ ? &schema_ : nullptr; }
    NATS* get_nats() { return nats_; }

private:
    void emit_status(relay_connection_status_t status) {
        for (size_t i = 0; i < status_cb_count_; i++) {
            if (status_callbacks_[i]) {
                status_callbacks_[i](status);
            }
        }
    }

    void flush_offline_buffer() {
        const char* subject;
        const char* payload;
        size_t payload_len;
        size_t flushed = 0;

        while (offline_buffer_.pop(&subject, &payload, &payload_len)) {
            if (nats_) {
                nats_->jetstream_publish(subject, payload, [](NATS::msg msg) {}, NULL);
                flushed++;
            }
        }
        if (flushed > 0) {
            RELAY_LOGI(RELAY_LOG_TAG, "Flushed %zu buffered messages", flushed);
        }
    }

    // Static instance pointer for schema callback (only one RelayTransport exists)
    static RelayTransport* s_instance_;

    void fetch_schema() {
        char subject[RELAY_MAX_SUBJECT_LEN];
        relay::internal::subject_schema_get(subject, sizeof(subject), org_id_);

        char payload[128];
        snprintf(payload, sizeof(payload), "{\"id\":\"%s\"}", device_id_);

        if (!nats_) return;

        s_instance_ = this;
        RELAY_LOGI(RELAY_LOG_TAG, "REQ %s", subject);

        nats_->request(subject, payload, [](NATS::msg msg) {
            if (msg.data && msg.size > 0) {
                RELAY_LOGI(RELAY_LOG_TAG, "Schema response (%d bytes): %.*s", msg.size, msg.size, msg.data);
                if (s_instance_) {
                    s_instance_->parse_schema(msg.data, msg.size);
                }
            } else {
                RELAY_LOGW(RELAY_LOG_TAG, "Schema fetch failed (non-fatal)");
            }
        });
    }

    void parse_schema(const char* json, size_t len) {
        cJSON* root = cJSON_ParseWithLength(json, len);
        if (!root) {
            RELAY_LOGW(RELAY_LOG_TAG, "Schema JSON parse failed");
            return;
        }

        // Check status == "DEVICE_SCHEMA_FETCH_SUCCESS"
        cJSON* status = cJSON_GetObjectItem(root, "status");
        if (!status || !cJSON_IsString(status) ||
            strcmp(status->valuestring, "DEVICE_SCHEMA_FETCH_SUCCESS") != 0) {
            RELAY_LOGW(RELAY_LOG_TAG, "Schema fetch status: %s",
                     (status && cJSON_IsString(status)) ? status->valuestring : "unknown");
            cJSON_Delete(root);
            return;
        }

        // Navigate to data.schema
        cJSON* data = cJSON_GetObjectItem(root, "data");
        if (!data) { cJSON_Delete(root); return; }
        cJSON* schema_obj = cJSON_GetObjectItem(data, "schema");
        if (!schema_obj || !cJSON_IsObject(schema_obj)) { cJSON_Delete(root); return; }

        // Each key is a metric name, value is {"type": "number", "unit": "...", ...}
        schema_.count = 0;
        cJSON* field = schema_obj->child;
        while (field && schema_.count < RELAY_MAX_SCHEMA_FIELDS) {
            if (cJSON_IsObject(field) && field->string) {
                relay_schema_field_t& f = schema_.fields[schema_.count];
                strncpy(f.name, field->string, RELAY_MAX_FIELD_NAME_LEN - 1);
                f.name[RELAY_MAX_FIELD_NAME_LEN - 1] = '\0';

                cJSON* type_item = cJSON_GetObjectItem(field, "type");
                if (type_item && cJSON_IsString(type_item)) {
                    const char* type_str = type_item->valuestring;
                    if (strcmp(type_str, "number") == 0) f.type = RELAY_FIELD_NUMBER;
                    else if (strcmp(type_str, "string") == 0) f.type = RELAY_FIELD_STRING;
                    else if (strcmp(type_str, "boolean") == 0) f.type = RELAY_FIELD_BOOLEAN;
                    else if (strcmp(type_str, "json") == 0) f.type = RELAY_FIELD_JSON;
                    else { field = field->next; continue; }

                    RELAY_LOGI(RELAY_LOG_TAG, "  Schema: %s (%s)", f.name, type_str);
                    schema_.count++;
                }
            }
            field = field->next;
        }

        cJSON_Delete(root);

        if (schema_.count > 0) {
            schema_loaded_ = true;
            RELAY_LOGI(RELAY_LOG_TAG, "Schema loaded: %zu fields", schema_.count);
        }
    }

    NATS* nats_;
    bool connected_;
    bool has_connected_once_;
    bool schema_loaded_;
    unsigned long reconnect_last_attempt_;
    reconnect_fn_t reconnect_fn_;

    char org_id_[RELAY_MAX_ORG_ID_LEN];
    char device_id_[RELAY_MAX_DEVICE_ID_LEN];
    char env_[RELAY_MAX_ENV_LEN];

    relay_schema_t schema_;
    relay::internal::OfflineBuffer offline_buffer_;

    relay_status_cb_t status_callbacks_[RELAY_MAX_STATUS_LISTENERS];
    size_t status_cb_count_;
};

// Static member definition
inline RelayTransport* RelayTransport::s_instance_ = nullptr;

#endif // RELAY_TRANSPORT_H
