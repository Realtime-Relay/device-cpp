#ifndef RELAY_DEVICE_H
#define RELAY_DEVICE_H

#include "relay/types.h"
#include "relay/errors.h"
#include "relay/internal/transport.h"
#include "relay/internal/msgpack.h"
#include "relay/internal/json_to_msgpack.h"
#include "cJSON.h"
#include "relay/connection.h"
#include "relay/internal/callback_dispatch.h"

#if RELAY_ENABLE_TIME
#include "relay/time.h"
#endif
#if RELAY_ENABLE_TELEMETRY
#include "relay/telemetry.h"
#endif
#if RELAY_ENABLE_EVENT
#include "relay/event.h"
#endif
#if RELAY_ENABLE_COMMAND
#include "relay/command.h"
#endif
#if RELAY_ENABLE_RPC
#include "relay/rpc.h"
#endif
#if RELAY_ENABLE_CONFIG
#include "relay/config.h"
#endif
#if RELAY_ENABLE_LOG
#include "relay/log.h"
#endif
#if RELAY_ENABLE_OTA
#include "relay/ota.h"
#endif

#include "espidf_nats.h"
#include "relay/internal/nkey.h"
#include <esp_log.h>
#include "esp_timer.h"
#include "esp_crt_bundle.h"

// ============================================================================
// Inline implementations for subsystem methods
// (defined here so RelayTransport is fully visible)
// ============================================================================

// --- ConnectionManager ---
inline relay_err_t ConnectionManager::on_status(relay_status_cb_t callback) {
    if (!callback) return RELAY_ERR_VALIDATION;
    transport_->on_status(callback);
    return RELAY_OK;
}

inline bool ConnectionManager::is_connected() const {
    return transport_->is_connected();
}

// --- TelemetryManager ---
#if RELAY_ENABLE_TELEMETRY
inline relay_err_t TelemetryManager::publish_number(const char* metric, double value) {
    relay_err_t err = validate_metric(metric, RELAY_FIELD_NUMBER);
    if (err != RELAY_OK) return err;
    uint8_t buf[RELAY_MAX_PAYLOAD_SIZE];
    relay::internal::MsgpackWriter w(buf, sizeof(buf));
    w.write_map(2);
    w.write_str("value");
    w.write_double(value);
    w.write_str("timestamp");
    w.write_int(get_timestamp());
    if (w.has_error()) return RELAY_ERR_PAYLOAD_TOO_LARGE;
    return publish_metric_bin(metric, w.data(), w.size());
}

inline relay_err_t TelemetryManager::publish_string(const char* metric, const char* value) {
    relay_err_t err = validate_metric(metric, RELAY_FIELD_STRING);
    if (err != RELAY_OK) return err;
    uint8_t buf[RELAY_MAX_PAYLOAD_SIZE];
    relay::internal::MsgpackWriter w(buf, sizeof(buf));
    w.write_map(2);
    w.write_str("value");
    w.write_str(value);
    w.write_str("timestamp");
    w.write_int(get_timestamp());
    if (w.has_error()) return RELAY_ERR_PAYLOAD_TOO_LARGE;
    return publish_metric_bin(metric, w.data(), w.size());
}

inline relay_err_t TelemetryManager::publish_bool(const char* metric, bool value) {
    relay_err_t err = validate_metric(metric, RELAY_FIELD_BOOLEAN);
    if (err != RELAY_OK) return err;
    uint8_t buf[RELAY_MAX_PAYLOAD_SIZE];
    relay::internal::MsgpackWriter w(buf, sizeof(buf));
    w.write_map(2);
    w.write_str("value");
    w.write_bool(value);
    w.write_str("timestamp");
    w.write_int(get_timestamp());
    if (w.has_error()) return RELAY_ERR_PAYLOAD_TOO_LARGE;
    return publish_metric_bin(metric, w.data(), w.size());
}

inline relay_err_t TelemetryManager::publish_json(const char* metric, const cJSON* json_value) {
    relay_err_t err = validate_metric(metric, RELAY_FIELD_JSON);
    if (err != RELAY_OK) return err;
    uint8_t buf[RELAY_MAX_PAYLOAD_SIZE];
    relay::internal::MsgpackWriter w(buf, sizeof(buf));
    w.write_map(2);
    w.write_str("value");
    if (!relay::internal::CJsonToMsgpack::convert(w, json_value)) return RELAY_ERR_VALIDATION;
    w.write_str("timestamp");
    w.write_int(get_timestamp());
    if (w.has_error()) return RELAY_ERR_PAYLOAD_TOO_LARGE;
    return publish_metric_bin(metric, w.data(), w.size());
}

inline relay_err_t TelemetryManager::validate_metric(const char* metric, relay_field_type_t expected_type) {
    if (!relay::internal::validate_token(metric)) return RELAY_ERR_VALIDATION;
    const relay_schema_t* schema = transport_->get_schema();
    if (!schema) return RELAY_OK;
    for (size_t i = 0; i < schema->count; i++) {
        if (strcmp(schema->fields[i].name, metric) == 0) {
            return (schema->fields[i].type == expected_type) ? RELAY_OK : RELAY_ERR_VALIDATION;
        }
    }
    return RELAY_ERR_VALIDATION;
}

inline relay_err_t TelemetryManager::publish_metric_bin(const char* metric, const uint8_t* data, size_t len) {
    char subject[RELAY_MAX_SUBJECT_LEN];
    relay_err_t err = relay::internal::subject_telemetry(
        subject, sizeof(subject),
        transport_->get_org_id(), transport_->get_env(),
        transport_->get_device_id(), metric);
    if (err != RELAY_OK) return err;
    // Async path — non-blocking, queued via transport's publisher task.
    return transport_->publish_async(subject, data, len);
}

inline int64_t TelemetryManager::get_timestamp() {
#if RELAY_ENABLE_TIME
    if (time_mgr_) return time_mgr_->now();
#endif
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (int64_t)tv.tv_sec * 1000LL + (int64_t)tv.tv_usec / 1000LL;
}
#endif // RELAY_ENABLE_TELEMETRY

// --- EventManager ---
#if RELAY_ENABLE_EVENT
inline relay_err_t EventManager::send_number(const char* event_name, double value) {
    uint8_t buf[RELAY_MAX_PAYLOAD_SIZE];
    relay::internal::MsgpackWriter w(buf, sizeof(buf));
    w.write_map(2);
    w.write_str("value");
    w.write_double(value);
    w.write_str("timestamp");
    w.write_int(get_timestamp());
    if (w.has_error()) return RELAY_ERR_PAYLOAD_TOO_LARGE;
    return send_bin(event_name, w.data(), w.size());
}

inline relay_err_t EventManager::send_string(const char* event_name, const char* value) {
    uint8_t buf[RELAY_MAX_PAYLOAD_SIZE];
    relay::internal::MsgpackWriter w(buf, sizeof(buf));
    w.write_map(2);
    w.write_str("value");
    w.write_str(value);
    w.write_str("timestamp");
    w.write_int(get_timestamp());
    if (w.has_error()) return RELAY_ERR_PAYLOAD_TOO_LARGE;
    return send_bin(event_name, w.data(), w.size());
}

inline relay_err_t EventManager::send_bool(const char* event_name, bool value) {
    uint8_t buf[RELAY_MAX_PAYLOAD_SIZE];
    relay::internal::MsgpackWriter w(buf, sizeof(buf));
    w.write_map(2);
    w.write_str("value");
    w.write_bool(value);
    w.write_str("timestamp");
    w.write_int(get_timestamp());
    if (w.has_error()) return RELAY_ERR_PAYLOAD_TOO_LARGE;
    return send_bin(event_name, w.data(), w.size());
}

inline relay_err_t EventManager::send_json(const char* event_name, const cJSON* json_value) {
    uint8_t buf[RELAY_MAX_PAYLOAD_SIZE];
    relay::internal::MsgpackWriter w(buf, sizeof(buf));
    w.write_map(2);
    w.write_str("value");
    if (!relay::internal::CJsonToMsgpack::convert(w, json_value)) return RELAY_ERR_VALIDATION;
    w.write_str("timestamp");
    w.write_int(get_timestamp());
    if (w.has_error()) return RELAY_ERR_PAYLOAD_TOO_LARGE;
    return send_bin(event_name, w.data(), w.size());
}

inline relay_err_t EventManager::send_bin(const char* event_name, const uint8_t* data, size_t len) {
    if (!relay::internal::validate_token(event_name)) return RELAY_ERR_VALIDATION;
    char subject[RELAY_MAX_SUBJECT_LEN];
    relay_err_t err = relay::internal::subject_event(
        subject, sizeof(subject),
        transport_->get_org_id(), transport_->get_env(),
        transport_->get_device_id(), event_name);
    if (err != RELAY_OK) return err;
    // Async path — non-blocking, queued via transport's publisher task.
    return transport_->publish_async(subject, data, len);
}

inline int64_t EventManager::get_timestamp() {
#if RELAY_ENABLE_TIME
    if (time_mgr_) return time_mgr_->now();
#endif
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (int64_t)tv.tv_sec * 1000LL + (int64_t)tv.tv_usec / 1000LL;
}
#endif

// --- LogManager ---
#if RELAY_ENABLE_LOG
inline void LogManager::log_va(relay_log_level_t level, const char* fmt, va_list args) {
    if (!fmt) return;

    // Format into a stack-local buffer. Caps at RELAY_LOG_ENTRY_MAX_LEN
    // (default 256). Truncation is silent — the wire payload is still
    // valid; the user just sees a shortened message.
    char data[RELAY_LOG_ENTRY_MAX_LEN];
    int n = vsnprintf(data, sizeof(data), fmt, args);
    if (n < 0) {
        data[0] = '\0';
    }
    // vsnprintf guarantees null-termination at sizeof(data)-1 on truncation.

    const char* type_str =
        (level == RELAY_LOG_INFO) ? "info" :
        (level == RELAY_LOG_WARN) ? "warn" : "error";

    // Console mirror — preserve the dev-time visibility users expect.
    if (level == RELAY_LOG_INFO)       RELAY_LOGI("relay-log", "%s", data);
    else if (level == RELAY_LOG_WARN)  RELAY_LOGW("relay-log", "%s", data);
    else                               RELAY_LOGE("relay-log", "%s", data);

    // Build subject: <org>.<env>.logs.<device>.<level>
    char subject[RELAY_MAX_SUBJECT_LEN];
    relay_err_t err = relay::internal::subject_log(
        subject, sizeof(subject),
        transport_->get_org_id(), transport_->get_env(),
        transport_->get_device_id(), type_str);
    if (err != RELAY_OK) return;

    // Compute a strictly-monotonic ms timestamp via CAS. Influx upserts on
    // (measurement, tag-set, _field, _time); without this, two logs that
    // land in the same ms collide and one overwrites the other.
    int64_t now = wallclock_ms();
    int64_t prev = last_timestamp_.load(std::memory_order_relaxed);
    int64_t ts;
    do {
        ts = (now > prev) ? now : prev + 1;
    } while (!last_timestamp_.compare_exchange_weak(
        prev, ts, std::memory_order_relaxed));

    // Encode {type, timestamp, data} as msgpack into a stack buffer,
    // then hand to the transport's async publisher.
    uint8_t buf[RELAY_PUBLISH_PAYLOAD_SIZE];
    relay::internal::MsgpackWriter w(buf, sizeof(buf));
    w.write_map(3);
    w.write_str("type");
    w.write_str(type_str);
    w.write_str("timestamp");
    w.write_int(ts);
    w.write_str("data");
    w.write_str(data);   // null-terminated by vsnprintf
    if (w.has_error()) return;

    // Fire-and-forget. publish_async returns immediately after queueing;
    // failures (queue full, disconnected) are swallowed silently here —
    // logs are best-effort. Backpressure is governed by the queue's
    // drop policy (DROP_OLDEST by default) so old entries cycle out
    // when we run hot.
    transport_->publish_async(subject, w.data(), w.size());
}

inline void LogManager::info(const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    log_va(RELAY_LOG_INFO, fmt, args);
    va_end(args);
}

inline void LogManager::warn(const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    log_va(RELAY_LOG_WARN, fmt, args);
    va_end(args);
}

inline void LogManager::error(const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    log_va(RELAY_LOG_ERROR, fmt, args);
    va_end(args);
}

inline int64_t LogManager::wallclock_ms() const {
#if RELAY_ENABLE_TIME
    if (time_mgr_) return time_mgr_->now();
#endif
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (int64_t)tv.tv_sec * 1000LL + (int64_t)tv.tv_usec / 1000LL;
}
#endif // RELAY_ENABLE_LOG

// --- CommandManager ---
#if RELAY_ENABLE_COMMAND
inline relay_err_t CommandManager::listen(const char* name, relay_data_cb_t callback) {
    if (!relay::internal::validate_token(name)) return RELAY_ERR_VALIDATION;
    if (!callback) return RELAY_ERR_VALIDATION;

    char subject[RELAY_MAX_SUBJECT_LEN];
    relay_err_t err = relay::internal::subject_command(
        subject, sizeof(subject),
        transport_->get_org_id(), transport_->get_env(),
        transport_->get_device_id(), name);
    if (err != RELAY_OK) return err;

    // Allocate a dispatch slot and get the corresponding static trampoline
    int slot = relay::internal::dispatch_alloc_data(callback);
    if (slot < 0) return RELAY_ERR_BUFFER_FULL;

    sub_cb trampoline = relay::internal::dispatch_get_trampoline(slot);
    int sid = transport_->subscribe(subject, trampoline);
    if (sid < 0) {
        relay::internal::dispatch_free(slot);
        return RELAY_ERR_SUBSCRIBE_FAILED;
    }

    // Store slot index as subscription_id for cleanup
    err = listeners_.add(name, callback, slot);
    if (err != RELAY_OK) {
        relay::internal::dispatch_free(slot);
        return err;
    }

    RELAY_LOGI("relay-cmd", "Listening for command '%s' on %s", name, subject);
    return RELAY_OK;
}

inline relay_err_t CommandManager::off(const char* name) {
    int slot = -1;
    relay_err_t err = listeners_.remove(name, &slot);
    if (err != RELAY_OK) return err;
    relay::internal::dispatch_free(slot);
    RELAY_LOGI("relay-cmd", "Stopped listening for command '%s'", name);
    return RELAY_OK;
}

inline void CommandManager::rebind_all() {
    listeners_.for_each_active(
        [this](const char* name, relay_data_cb_t /*cb*/, int slot) {
            char subject[RELAY_MAX_SUBJECT_LEN];
            relay_err_t err = relay::internal::subject_command(
                subject, sizeof(subject),
                transport_->get_org_id(), transport_->get_env(),
                transport_->get_device_id(), name);
            if (err != RELAY_OK) {
                RELAY_LOGW("relay-cmd", "rebind: subject build failed for '%s'", name);
                return;
            }
            sub_cb trampoline = relay::internal::dispatch_get_trampoline(slot);
            if (!trampoline) {
                RELAY_LOGW("relay-cmd", "rebind: no trampoline for slot=%d ('%s')", slot, name);
                return;
            }
            int sid = transport_->subscribe(subject, trampoline);
            if (sid < 0) {
                RELAY_LOGE("relay-cmd", "rebind: subscribe failed for '%s'", name);
                return;
            }
            RELAY_LOGI("relay-cmd", "Rebound command '%s' on %s", name, subject);
        });
}
#endif

// --- RpcManager ---
#if RELAY_ENABLE_RPC
inline relay_err_t relay_rpc_request_t::respond(const cJSON* data) {
    if (!_transport || !_reply_subject) return RELAY_ERR_NOT_CONNECTED;

    cJSON* response = cJSON_CreateObject();
    cJSON_AddStringToObject(response, "status", "ok");
    if (data) {
        cJSON_AddItemToObject(response, "data", cJSON_Duplicate(data, 1));
    } else {
        cJSON_AddNullToObject(response, "data");
    }

    char* json_str = cJSON_PrintUnformatted(response);
    cJSON_Delete(response);
    if (!json_str) return RELAY_ERR_PAYLOAD_TOO_LARGE;

    NATS* nats = _transport->get_nats();
    relay_err_t err = RELAY_ERR_NOT_CONNECTED;
    if (nats) {
        nats->publish(_reply_subject, json_str);
        err = RELAY_OK;
    }
    free(json_str);
    return err;
}

inline relay_err_t relay_rpc_request_t::error(const cJSON* data) {
    if (!_transport || !_reply_subject) return RELAY_ERR_NOT_CONNECTED;

    cJSON* response = cJSON_CreateObject();
    cJSON_AddStringToObject(response, "status", "error");
    if (data) {
        cJSON_AddItemToObject(response, "data", cJSON_Duplicate(data, 1));
    } else {
        cJSON_AddNullToObject(response, "data");
    }

    char* json_str = cJSON_PrintUnformatted(response);
    cJSON_Delete(response);
    if (!json_str) return RELAY_ERR_PAYLOAD_TOO_LARGE;

    NATS* nats = _transport->get_nats();
    relay_err_t err = RELAY_ERR_NOT_CONNECTED;
    if (nats) {
        nats->publish(_reply_subject, json_str);
        err = RELAY_OK;
    }
    free(json_str);
    return err;
}

inline relay_err_t RpcManager::listen(const char* name, relay_rpc_cb_t callback) {
    if (!relay::internal::validate_token(name)) return RELAY_ERR_VALIDATION;
    if (!callback) return RELAY_ERR_VALIDATION;

    char subject[RELAY_MAX_SUBJECT_LEN];
    relay_err_t err = relay::internal::subject_rpc(
        subject, sizeof(subject),
        transport_->get_org_id(), transport_->get_env(),
        transport_->get_device_id(), name);
    if (err != RELAY_OK) return err;

    // Allocate RPC dispatch slot with transport for respond/error
    int slot = relay::internal::dispatch_alloc_rpc(callback, transport_);
    if (slot < 0) return RELAY_ERR_BUFFER_FULL;

    sub_cb trampoline = relay::internal::dispatch_get_trampoline(slot);
    int sid = transport_->subscribe(subject, trampoline);
    if (sid < 0) {
        relay::internal::dispatch_free(slot);
        return RELAY_ERR_SUBSCRIBE_FAILED;
    }

    err = listeners_.add(name, callback, slot);
    if (err != RELAY_OK) {
        relay::internal::dispatch_free(slot);
        return err;
    }

    RELAY_LOGI("relay-rpc", "Listening for RPC '%s' on %s", name, subject);
    return RELAY_OK;
}

inline relay_err_t RpcManager::off(const char* name) {
    int slot = -1;
    relay_err_t err = listeners_.remove(name, &slot);
    if (err != RELAY_OK) return err;
    relay::internal::dispatch_free(slot);
    RELAY_LOGI("relay-rpc", "Stopped listening for RPC '%s'", name);
    return RELAY_OK;
}

inline void RpcManager::rebind_all() {
    listeners_.for_each_active(
        [this](const char* name, relay_rpc_cb_t /*cb*/, int slot) {
            char subject[RELAY_MAX_SUBJECT_LEN];
            relay_err_t err = relay::internal::subject_rpc(
                subject, sizeof(subject),
                transport_->get_org_id(), transport_->get_env(),
                transport_->get_device_id(), name);
            if (err != RELAY_OK) {
                RELAY_LOGW("relay-rpc", "rebind: subject build failed for '%s'", name);
                return;
            }
            sub_cb trampoline = relay::internal::dispatch_get_trampoline(slot);
            if (!trampoline) {
                RELAY_LOGW("relay-rpc", "rebind: no trampoline for slot=%d ('%s')", slot, name);
                return;
            }
            int sid = transport_->subscribe(subject, trampoline);
            if (sid < 0) {
                RELAY_LOGE("relay-rpc", "rebind: subscribe failed for '%s'", name);
                return;
            }
            RELAY_LOGI("relay-rpc", "Rebound RPC '%s' on %s", name, subject);
        });
}
#endif

// --- ConfigManager ---
#if RELAY_ENABLE_CONFIG
// Static callback slots for config (one-shot)
static relay_config_get_cb_t s_config_get_cb_ = nullptr;
static relay_config_set_cb_t s_config_set_cb_ = nullptr;

inline relay_err_t ConfigManager::get(relay_config_get_cb_t callback) {
    if (!transport_->is_connected()) return RELAY_ERR_NOT_CONNECTED;
    if (!callback) return RELAY_ERR_VALIDATION;

    s_config_get_cb_ = callback;

    char subject[RELAY_MAX_SUBJECT_LEN];
    relay::internal::subject_config_get(subject, sizeof(subject), transport_->get_org_id());

    char payload[128];
    snprintf(payload, sizeof(payload), "{\"id\":\"%s\"}", transport_->get_device_id());

    return transport_->request(subject, payload, [](NATS::msg msg) {
        if (!s_config_get_cb_) return;

        if (!msg.data || msg.size <= 0) {
            s_config_get_cb_(RELAY_ERR_TIMEOUT, nullptr, 0);
            s_config_get_cb_ = nullptr;
            return;
        }

        // Parse response, extract data.config
        cJSON* root = cJSON_ParseWithLength(msg.data, msg.size);
        if (!root) {
            s_config_get_cb_(RELAY_ERR_VALIDATION, nullptr, 0);
            s_config_get_cb_ = nullptr;
            return;
        }

        cJSON* status = cJSON_GetObjectItem(root, "status");
        if (!status || !cJSON_IsString(status) ||
            strcmp(status->valuestring, "DEVICE_CONFIG_FETCH_SUCCESS") != 0) {
            s_config_get_cb_(RELAY_ERR_VALIDATION, nullptr, 0);
            cJSON_Delete(root);
            s_config_get_cb_ = nullptr;
            return;
        }

        cJSON* data = cJSON_GetObjectItem(root, "data");
        cJSON* config_obj = data ? cJSON_GetObjectItem(data, "config") : nullptr;

        if (config_obj) {
            char* config_str = cJSON_PrintUnformatted(config_obj);
            if (config_str) {
                s_config_get_cb_(RELAY_OK, config_str, strlen(config_str));
                free(config_str);
            } else {
                s_config_get_cb_(RELAY_ERR_VALIDATION, nullptr, 0);
            }
        } else {
            s_config_get_cb_(RELAY_OK, "{}", 2);
        }

        cJSON_Delete(root);
        s_config_get_cb_ = nullptr;
    });
}

inline relay_err_t ConfigManager::set(const cJSON* data, relay_config_set_cb_t callback) {
    if (!transport_->is_connected()) return RELAY_ERR_NOT_CONNECTED;
    if (!data || !callback) return RELAY_ERR_VALIDATION;

    s_config_set_cb_ = callback;

    char subject[RELAY_MAX_SUBJECT_LEN];
    relay::internal::subject_config_set(subject, sizeof(subject), transport_->get_org_id());

    // Build {"id": "<deviceId>", "config": <cJSON>}
    cJSON* wrapper = cJSON_CreateObject();
    cJSON_AddStringToObject(wrapper, "id", transport_->get_device_id());
    cJSON_AddItemToObject(wrapper, "config", cJSON_Duplicate(data, 1));
    char* payload = cJSON_PrintUnformatted(wrapper);
    cJSON_Delete(wrapper);
    if (!payload) return RELAY_ERR_PAYLOAD_TOO_LARGE;

    relay_err_t err = transport_->request(subject, payload, [](NATS::msg msg) {
        if (s_config_set_cb_) {
            if (msg.data && msg.size > 0) {
                s_config_set_cb_(RELAY_OK);
            } else {
                s_config_set_cb_(RELAY_ERR_TIMEOUT);
            }
            s_config_set_cb_ = nullptr;
        }
    });
    free(payload);
    return err;
}
#endif

// --- OTAManager (large; implemented in its own engine header) ---
#if RELAY_ENABLE_OTA
#include "relay/internal/ota_engine.h"
#endif

// ============================================================================
// RelayDevice - Main class
// ============================================================================

class RelayDevice {
public:
    // Subsystem accessors (public, declared before private for init order)
    ConnectionManager connection;
#if RELAY_ENABLE_TIME
    TimeManager time;
#endif
#if RELAY_ENABLE_TELEMETRY
    TelemetryManager telemetry;
#endif
#if RELAY_ENABLE_EVENT
    EventManager event;
#endif
#if RELAY_ENABLE_COMMAND
    CommandManager command;
#endif
#if RELAY_ENABLE_RPC
    RpcManager rpc;
#endif
#if RELAY_ENABLE_CONFIG
    ConfigManager config_mgr;
#endif
#if RELAY_ENABLE_LOG
    LogManager log;
#endif
#if RELAY_ENABLE_OTA
    OTAManager ota;
#endif

    RelayDevice(const relay_device_config_t& config)
        : connection(&transport_)
#if RELAY_ENABLE_TIME
        , time()
#endif
#if RELAY_ENABLE_TELEMETRY
        , telemetry(&transport_
#if RELAY_ENABLE_TIME
            , &time
#endif
        )
#endif
#if RELAY_ENABLE_EVENT
        , event(&transport_
#if RELAY_ENABLE_TIME
            , &time
#endif
        )
#endif
#if RELAY_ENABLE_COMMAND
        , command(&transport_)
#endif
#if RELAY_ENABLE_RPC
        , rpc(&transport_)
#endif
#if RELAY_ENABLE_CONFIG
        , config_mgr(&transport_)
#endif
#if RELAY_ENABLE_LOG
        , log(&transport_
#if RELAY_ENABLE_TIME
            , &time
#endif
        )
#endif
#if RELAY_ENABLE_OTA
        , ota(&transport_)
#endif
        , config_(config)
        , nats_(nullptr)
        , transport_()
    {}

    ~RelayDevice() {
        disconnect();
        if (nats_) {
            delete nats_;
            nats_ = nullptr;
        }
    }

    relay_err_t connect() {
        if (!config_.api_key || !config_.secret) {
            return RELAY_ERR_INVALID_CONFIG;
        }

        s_device_ = this;
        transport_.set_reconnect_fn(static_reconnect);
        transport_.set_on_reconnect_handler(&RelayDevice::on_reconnected_static, this);

        relay_err_t err = create_nats_client();
        if (err != RELAY_OK) return err;

#if RELAY_ENABLE_TIME
        time.init();
#endif

        relay_err_t cerr = transport_.connect(config_);
#if RELAY_ENABLE_OTA
        // Start OTA only once connected: subscribes firmware_update, runs the
        // boot sequence (post-install verify / rollback report), fetches the
        // HTTP token, and arms the first poll.
        if (cerr == RELAY_OK) ota.start(config_.api_key);
#endif
        return cerr;
    }

    relay_err_t reconnect() {
        // Tear down old client
        if (nats_) {
            delete nats_;
            nats_ = nullptr;
        }

        relay_err_t err = create_nats_client();
        if (err != RELAY_OK) return err;

        return transport_.connect(config_);
    }

    relay_err_t disconnect() {
        // Logs (and telemetry/events) drain via the transport's
        // publisher_drain inside transport_.disconnect().
        return transport_.disconnect();
    }

private:
    relay_err_t create_nats_client() {
        nats_tls_config_t tls_config = {};
#if RELAY_NATS_TLS
        tls_config.enabled = true;
        tls_config.crt_bundle_attach = (void*)esp_crt_bundle_attach;
#else
        tls_config.enabled = false;
#endif

        // Parse RELAY_NATS_URL into device-owned buffers. Upstream's
        // create_websocket_uri stack-allocates hostname/path and stores
        // those pointers in the client — they dangle after it returns.
        if (parse_ws_url(RELAY_NATS_URL, ws_host_, sizeof(ws_host_),
                         &ws_port_, ws_path_, sizeof(ws_path_), &ws_tls_) != 0) {
            return RELAY_ERR_INVALID_CONFIG;
        }
#if RELAY_NATS_TLS
        tls_config.enabled = ws_tls_;
#endif
        nats_ = NATS::create_websocket(ws_host_, ws_port_,
                                        nullptr, nullptr,
                                        ws_tls_ ? &tls_config : nullptr,
                                        ws_path_);
        if (!nats_) {
            return RELAY_ERR_CONNECT_FAILED;
        }

        // Derive NKey public key from the seed once; upstream needs it in CONNECT.
        if (config_.secret == nullptr) return RELAY_ERR_INVALID_CONFIG;
        uint8_t raw_seed[32];
        uint8_t key_type;
        if (NATSNKey::decode_seed(config_.secret, raw_seed, &key_type) != 0) {
            return RELAY_ERR_INVALID_CONFIG;
        }
        uint8_t pk[32], sk[64];
        NATSEd25519::seed_keypair(pk, sk, raw_seed);
        memset(raw_seed, 0, sizeof(raw_seed));
        memset(sk, 0, sizeof(sk));
        if (NATSNKey::encode_public(pk, key_type, nkey_public_, sizeof(nkey_public_)) != 0) {
            return RELAY_ERR_INVALID_CONFIG;
        }

        nats_auth_config_t auth = {};
        auth.method = NATS_AUTH_CREDENTIALS;
        auth.jwt = config_.api_key;
        auth.nkey_seed = config_.secret;
        auth.nkey_public = nkey_public_;
        auth.sign_fn = &RelayDevice::nkey_sign_cb;
        nats_->set_auth(&auth);
        nats_->max_outstanding_pings = RELAY_MAX_OUTSTANDING_PINGS;

        transport_.set_nats(nats_);
        return RELAY_OK;
    }
public:

    void process() {
        transport_.process();
        // Logs/telemetry/events are drained by the transport's publisher
        // task — no per-subsystem tick required.
#if RELAY_ENABLE_OTA
        ota.tick();   // OTA discovery: poll timer + reconcile flag
#endif
    }

private:
    relay_device_config_t config_;
    NATS* nats_;
    RelayTransport transport_;
    char nkey_public_[64];
    char ws_host_[128];
    char ws_path_[128];
    int  ws_port_ = 0;
    bool ws_tls_  = false;

    // Parse "ws[s]://host[:port][/path]" into caller-owned buffers.
    // Returns 0 on success, -1 on malformed input.
    static int parse_ws_url(const char* uri,
                            char* host, size_t host_cap,
                            int* port_out,
                            char* path, size_t path_cap,
                            bool* is_tls_out) {
        if (uri == nullptr) return -1;
        bool tls;
        const char* p;
        if (strncmp(uri, "wss://", 6) == 0) { tls = true;  p = uri + 6; }
        else if (strncmp(uri, "ws://", 5) == 0) { tls = false; p = uri + 5; }
        else return -1;

        const char* colon = strchr(p, ':');
        const char* slash = strchr(p, '/');
        size_t host_len;
        int port = tls ? 443 : 80;
        if (colon != nullptr && (slash == nullptr || colon < slash)) {
            host_len = colon - p;
            port = atoi(colon + 1);
        } else if (slash != nullptr) {
            host_len = slash - p;
        } else {
            host_len = strlen(p);
        }
        if (host_len == 0 || host_len >= host_cap) return -1;
        memcpy(host, p, host_len);
        host[host_len] = '\0';

        if (slash != nullptr) {
            size_t path_len = strlen(slash);
            if (path_len >= path_cap) return -1;
            memcpy(path, slash, path_len + 1);
        } else {
            if (path_cap < 6) return -1;
            memcpy(path, "/nats", 6);
        }

        *port_out = port;
        *is_tls_out = tls;
        return 0;
    }

    static bool nkey_sign_cb(const uint8_t* nonce, size_t nonce_len,
                             uint8_t* signature, size_t* sig_len,
                             const char* seed) {
        uint8_t raw_seed[32];
        uint8_t key_type;
        if (NATSNKey::decode_seed(seed, raw_seed, &key_type) != 0) return false;
        uint8_t pk[32], sk[64];
        NATSEd25519::seed_keypair(pk, sk, raw_seed);
        NATSEd25519::sign_detached(signature, nonce, nonce_len, sk);
        memset(raw_seed, 0, sizeof(raw_seed));
        memset(sk, 0, sizeof(sk));
        if (sig_len) *sig_len = 64;
        return true;
    }

    static RelayDevice* s_device_;

    // Called by RelayTransport on every reconnect transition (initial
    // reconnect detection AND polled reconnect attempts). Re-binds
    // command/RPC listener subscriptions against the new NATS client.
    // The dispatch slots survive across reconnects, so listener identity
    // is stable; we just need to re-issue the NATS subscribe calls.
    static void on_reconnected_static(void* user_data) {
        auto* self = static_cast<RelayDevice*>(user_data);
        if (!self) return;
#if RELAY_ENABLE_COMMAND
        self->command.rebind_all();
#endif
#if RELAY_ENABLE_RPC
        self->rpc.rebind_all();
#endif
#if RELAY_ENABLE_OTA
        self->ota.rebind_all();
#endif
    }

    static relay_err_t static_reconnect() {
        if (s_device_) return s_device_->reconnect();
        return RELAY_ERR_CONNECT_FAILED;
    }
};

inline RelayDevice* RelayDevice::s_device_ = nullptr;

#endif // RELAY_DEVICE_H
