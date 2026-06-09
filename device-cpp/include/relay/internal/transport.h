#ifndef RELAY_TRANSPORT_H
#define RELAY_TRANSPORT_H

#include <string.h>
#include <stdio.h>
#include <esp_log.h>
#include <esp_timer.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/event_groups.h"
#include "relay/types.h"
#include "espidf_nats.h"
#include "cJSON.h"
#include "relay/internal/payload_pool.h"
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
        status_cb_count_(0),
        publisher_mutex_(nullptr),
        publisher_queue_(nullptr),
        publisher_events_(nullptr),
        publisher_task_handle_(nullptr),
        publisher_running_(false),
        publisher_accepting_(false),
        process_task_handle_(nullptr),
        process_running_(false),
        process_mutex_(nullptr),
        on_reconnect_handler_(nullptr),
        on_reconnect_user_data_(nullptr) {
        memset(org_id_, 0, sizeof(org_id_));
        memset(device_id_, 0, sizeof(device_id_));
        memset(env_, 0, sizeof(env_));

        memset(&schema_, 0, sizeof(schema_));
        memset(status_callbacks_, 0, sizeof(status_callbacks_));
    }

    typedef relay_err_t (*reconnect_fn_t)();
    typedef void (*reconnect_handler_t)(void* user_data);

    void set_nats(NATS* nats) { nats_ = nats; }
    void set_reconnect_fn(reconnect_fn_t fn) { reconnect_fn_ = fn; }

    // Internal hook fired immediately after a reconnect transition,
    // before user-facing status callbacks. RelayDevice uses this to
    // rebind command/rpc listeners against the new NATS client.
    // Single registration; called on every reconnect.
    void set_on_reconnect_handler(reconnect_handler_t fn, void* user_data) {
        on_reconnect_handler_ = fn;
        on_reconnect_user_data_ = user_data;
    }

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

        // Initialize publisher infrastructure on FIRST connect only;
        // reconnects re-use the same queue/pool/task. The task lives
        // until disconnect() so backlog is preserved across reconnects.
        if (!publisher_running_) {
            relay_err_t pub_err = publisher_start();
            if (pub_err != RELAY_OK) {
                RELAY_LOGE(RELAY_LOG_TAG, "Publisher task failed to start");
                nats_->disconnect();
                return pub_err;
            }
        }
        if (!process_running_) {
            relay_err_t proc_err = process_start();
            if (proc_err != RELAY_OK) {
                RELAY_LOGE(RELAY_LOG_TAG, "Process task failed to start");
                publisher_stop();
                nats_->disconnect();
                return proc_err;
            }
        }

        connected_ = true;
        has_connected_once_ = true;
        if (publisher_events_) {
            xEventGroupSetBits(publisher_events_, BIT_CONNECTED);
        }
        emit_status(RELAY_STATUS_CONNECTED);

        // Fetch schema (non-fatal)
        fetch_schema();

        return RELAY_OK;
    }

    relay_err_t disconnect() {
        // Stop accepting new entries but let already-queued ones drain.
        publisher_accepting_ = false;

        // Best-effort drain — wait up to RELAY_PUBLISH_DRAIN_TIMEOUT_MS
        // for the queue to empty. If NATS is already dead, this returns
        // when the timeout fires (entries dropped).
        publisher_drain(RELAY_PUBLISH_DRAIN_TIMEOUT_MS);

        // Tear down the publisher task before closing NATS so the task
        // can exit cleanly (it might be mid-publish).
        publisher_stop();
        process_stop();

        if (nats_) {
            nats_->disconnect();
        }
        connected_ = false;
        if (publisher_events_) {
            xEventGroupClearBits(publisher_events_, BIT_CONNECTED);
        }
        emit_status(RELAY_STATUS_DISCONNECTED);
        return RELAY_OK;
    }

    void process() {
        // Serialize with any other task that also drives process(). process()
        // can delete/recreate nats_ (reconnect path); a concurrent process()
        // on the old nats_ is a use-after-free. try-take so a second caller
        // simply skips this tick rather than racing.
        if (process_mutex_ && xSemaphoreTake(process_mutex_, 0) != pdTRUE) {
            return;
        }

        if (nats_) {
            nats_->process();

            // Poll the actual transport state
            NatsTransport* t = nats_->get_transport();
            bool nats_connected = nats_->connected && (t == nullptr || t->is_connected());

            if (!nats_connected && connected_) {
                // Just lost connection
                connected_ = false;
                nats_->connected = false;
                if (publisher_events_) {
                    xEventGroupClearBits(publisher_events_, BIT_CONNECTED);
                }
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
                        on_reconnected_();
                    }
                }
            } else if (nats_connected && !connected_ && has_connected_once_) {
                // Reconnected (detected via transport)
                on_reconnected_();
            }

            // Defensive: keep the publisher gate (BIT_CONNECTED) in lockstep
            // with connected_. The publisher task blocks on this bit, so any
            // desync between it and the real connection state would strand all
            // telemetry/log/event publishing while the link is actually up
            // (RPC replies use a direct send path and would still work — the
            // exact "RPC works but nothing else publishes" symptom). Forcing
            // the invariant every tick makes that stranding impossible.
            if (publisher_events_) {
                if (connected_) {
                    xEventGroupSetBits(publisher_events_, BIT_CONNECTED);
                } else {
                    xEventGroupClearBits(publisher_events_, BIT_CONNECTED);
                }
            }
        }

        if (process_mutex_) {
            xSemaphoreGive(process_mutex_);
        }
    }

    static unsigned long millis() {
        return (unsigned long)(xTaskGetTickCount() * portTICK_PERIOD_MS);
    }

    // Async publish — pushes (subject, payload) onto the shared
    // publisher queue and returns immediately. Called by LogManager,
    // TelemetryManager, EventManager. The publisher task drains the
    // queue and handles online/offline state via BIT_CONNECTED.
    //
    // Backpressure (when both pool and queue are full):
    //   RELAY_PUBLISH_BACKPRESSURE = 0 (default) → DROP_OLDEST: evict
    //                              the queue head + free its slot, retry.
    //   RELAY_PUBLISH_BACKPRESSURE = 1            → DROP_NEWEST: drop
    //                              the incoming entry, return BUFFER_FULL.
    //
    // Safe to call from any FreeRTOS task. ISRs are NOT supported —
    // mutex Take from ISR is undefined behavior.
    relay_err_t publish_async(const char* subject, const uint8_t* data, size_t len) {
        if (!subject || !data) return RELAY_ERR_VALIDATION;
        if (len == 0 || len > RELAY_PUBLISH_PAYLOAD_SIZE) return RELAY_ERR_PAYLOAD_TOO_LARGE;
        size_t subject_len = strlen(subject);
        if (subject_len == 0 || subject_len >= RELAY_MAX_SUBJECT_LEN) return RELAY_ERR_VALIDATION;

        if (!publisher_running_ || !publisher_accepting_) return RELAY_ERR_NOT_CONNECTED;
        if (!publisher_mutex_ || !publisher_queue_) return RELAY_ERR_NOT_CONNECTED;

        if (xSemaphoreTake(publisher_mutex_, portMAX_DELAY) != pdTRUE) {
            return RELAY_ERR_NOT_CONNECTED;
        }

        uint8_t slot = publisher_pool_.acquire();

        if (slot == relay::internal::PayloadPool::NONE) {
#if RELAY_PUBLISH_BACKPRESSURE == 0
            // DROP_OLDEST — pop the head of the queue, free its slot,
            // then re-acquire. The queue head is the oldest entry; its
            // slot becomes the home for the new entry.
            PublishItem old_item;
            if (xQueueReceive(publisher_queue_, &old_item, 0) == pdTRUE) {
                publisher_pool_.release(old_item.slot);
                slot = publisher_pool_.acquire();
            }
            if (slot == relay::internal::PayloadPool::NONE) {
                xSemaphoreGive(publisher_mutex_);
                return RELAY_ERR_BUFFER_FULL;
            }
#else
            // DROP_NEWEST
            xSemaphoreGive(publisher_mutex_);
            return RELAY_ERR_BUFFER_FULL;
#endif
        }

        memcpy(publisher_pool_.data(slot), data, len);

        PublishItem item;
        memset(&item, 0, sizeof(item));
        memcpy(item.subject, subject, subject_len);
        item.subject[subject_len] = '\0';
        item.slot = slot;
        item.len = static_cast<uint16_t>(len);

        if (xQueueSend(publisher_queue_, &item, 0) != pdTRUE) {
            // Queue full despite pool succeeding — shouldn't happen since
            // pool capacity == queue capacity, but guard anyway.
            publisher_pool_.release(slot);
            xSemaphoreGive(publisher_mutex_);
            return RELAY_ERR_BUFFER_FULL;
        }

        xSemaphoreGive(publisher_mutex_);
        return RELAY_OK;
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

    // Shared reconnect transition: invoked from process() whenever NATS
    // goes from "offline" to "online". Marks state, fires the internal
    // rebind hook (RelayDevice uses this for command/rpc re-subscription),
    // then signals the publisher task that the wire is open again.
    // Anything queued during the offline window flushes naturally as
    // the publisher task drains the queue.
    void on_reconnected_() {
        connected_ = true;

        // Internal hook (command/rpc rebind) runs FIRST — must complete
        // before the publisher task starts pumping again, so any inbound
        // commands arriving on the new subscriptions land on freshly-bound
        // dispatch slots.
        if (on_reconnect_handler_) {
            on_reconnect_handler_(on_reconnect_user_data_);
        }

        if (publisher_events_) {
            xEventGroupSetBits(publisher_events_, BIT_CONNECTED);
        }
        emit_status(RELAY_STATUS_RECONNECTED);
    }

    // ─── Async publisher infrastructure ────────────────────────────

    // Event group bit set/cleared as connection state flips.
    // Publisher task blocks on this when offline.
    static constexpr EventBits_t BIT_CONNECTED = (1 << 0);

    // Per-queue-entry record — fixed size for FreeRTOS xQueue (it copies
    // bytes). Holds the subject inline (avoids second pool) plus a pointer
    // (slot index) into the payload pool for the body.
    struct PublishItem {
        char     subject[RELAY_MAX_SUBJECT_LEN];
        uint8_t  slot;       // index into publisher_pool_
        uint16_t len;        // bytes in pool slot
    };

    relay_err_t publisher_start() {
        if (publisher_running_) return RELAY_OK;

        publisher_mutex_ = xSemaphoreCreateMutex();
        if (!publisher_mutex_) return RELAY_ERR_INTERNAL;

        publisher_queue_ = xQueueCreate(RELAY_PUBLISH_QUEUE_SIZE, sizeof(PublishItem));
        if (!publisher_queue_) {
            vSemaphoreDelete(publisher_mutex_);
            publisher_mutex_ = nullptr;
            return RELAY_ERR_INTERNAL;
        }

        publisher_events_ = xEventGroupCreate();
        if (!publisher_events_) {
            vQueueDelete(publisher_queue_);
            publisher_queue_ = nullptr;
            vSemaphoreDelete(publisher_mutex_);
            publisher_mutex_ = nullptr;
            return RELAY_ERR_INTERNAL;
        }

        publisher_running_ = true;
        publisher_accepting_ = true;

        BaseType_t ok = xTaskCreate(
            &RelayTransport::publisher_task_entry,
            "relay_publisher",
            RELAY_PUBLISH_TASK_STACK_SIZE,
            this,
            RELAY_PUBLISH_TASK_PRIORITY,
            &publisher_task_handle_);

        if (ok != pdPASS) {
            publisher_running_ = false;
            publisher_accepting_ = false;
            vEventGroupDelete(publisher_events_);
            publisher_events_ = nullptr;
            vQueueDelete(publisher_queue_);
            publisher_queue_ = nullptr;
            vSemaphoreDelete(publisher_mutex_);
            publisher_mutex_ = nullptr;
            return RELAY_ERR_INTERNAL;
        }

        return RELAY_OK;
    }

    // Block up to timeout_ms for the queue to empty. Returns when the
    // queue is empty OR timeout fires. Best-effort — does not guarantee
    // delivery (NATS may be down), only that the publisher task has had
    // a chance to drain.
    void publisher_drain(uint32_t timeout_ms) {
        if (!publisher_queue_) return;
        const TickType_t deadline = xTaskGetTickCount() + pdMS_TO_TICKS(timeout_ms);
        while (uxQueueMessagesWaiting(publisher_queue_) > 0) {
            if (xTaskGetTickCount() >= deadline) break;
            vTaskDelay(pdMS_TO_TICKS(10));
        }
    }

    void publisher_stop() {
        if (!publisher_running_) return;

        publisher_running_ = false;

        // Wake the task from xEventGroupWaitBits / xQueuePeek so it can
        // observe publisher_running_ == false and exit. We set the bit
        // even if not "really" connected — the task re-checks running_
        // immediately on wake.
        if (publisher_events_) {
            xEventGroupSetBits(publisher_events_, BIT_CONNECTED);
        }

        // Wait briefly for the task to exit on its own. If it doesn't
        // (e.g., stuck in nats publish), force-delete after timeout.
        const TickType_t deadline = xTaskGetTickCount() + pdMS_TO_TICKS(500);
        while (publisher_task_handle_ != nullptr && eTaskGetState(publisher_task_handle_) != eDeleted) {
            if (xTaskGetTickCount() >= deadline) break;
            vTaskDelay(pdMS_TO_TICKS(10));
        }
        if (publisher_task_handle_) {
            // Safe to delete; the task either already self-deleted (handle
            // is stale but we haven't observed eDeleted) or is stuck.
            vTaskDelete(publisher_task_handle_);
            publisher_task_handle_ = nullptr;
        }

        // Reclaim sync primitives + any remaining queued slots.
        if (publisher_queue_) {
            PublishItem leftover;
            while (xQueueReceive(publisher_queue_, &leftover, 0) == pdTRUE) {
                publisher_pool_.release(leftover.slot);
            }
            vQueueDelete(publisher_queue_);
            publisher_queue_ = nullptr;
        }
        if (publisher_events_) {
            vEventGroupDelete(publisher_events_);
            publisher_events_ = nullptr;
        }
        if (publisher_mutex_) {
            vSemaphoreDelete(publisher_mutex_);
            publisher_mutex_ = nullptr;
        }
    }

    static void publisher_task_entry(void* arg) {
        static_cast<RelayTransport*>(arg)->publisher_task_loop();
        vTaskDelete(nullptr);  // self-delete; clear of handle done in stop()
    }

    // The SDK owns the receive/dispatch cadence. Without this task, every
    // ack and timeout is bottlenecked on however often user code calls
    // process() — slow user loops cause acks to back up server-side until
    // the WS write buffer stalls and the connection drops.
    relay_err_t process_start() {
        if (process_running_) return RELAY_OK;
        if (!process_mutex_) process_mutex_ = xSemaphoreCreateMutex();
        process_running_ = true;
        BaseType_t ok = xTaskCreate(
            &RelayTransport::process_task_entry,
            "relay_process",
            RELAY_PROCESS_TASK_STACK_SIZE,
            this,
            RELAY_PROCESS_TASK_PRIORITY,
            &process_task_handle_);
        if (ok != pdPASS) {
            process_running_ = false;
            return RELAY_ERR_INTERNAL;
        }
        return RELAY_OK;
    }

    void process_stop() {
        if (!process_running_) return;
        process_running_ = false;
        const TickType_t deadline = xTaskGetTickCount() + pdMS_TO_TICKS(500);
        while (process_task_handle_ != nullptr && eTaskGetState(process_task_handle_) != eDeleted) {
            if (xTaskGetTickCount() >= deadline) break;
            vTaskDelay(pdMS_TO_TICKS(10));
        }
        if (process_task_handle_) {
            vTaskDelete(process_task_handle_);
            process_task_handle_ = nullptr;
        }
    }

    static void process_task_entry(void* arg) {
        static_cast<RelayTransport*>(arg)->process_task_loop();
        vTaskDelete(nullptr);
    }

    void process_task_loop() {
        const TickType_t period = pdMS_TO_TICKS(RELAY_PROCESS_INTERVAL_MS);
        while (process_running_) {
            // Reuse the existing public process() — it already does
            // nats_->process() + reconnect/state-transition handling.
            // User code can still call process() too; it's idempotent.
            process();
            vTaskDelay(period);
        }
    }

    void publisher_task_loop() {
        const TickType_t peek_timeout = pdMS_TO_TICKS(100);

        while (publisher_running_) {
            // Wait for connection. portMAX_DELAY blocks indefinitely, but we
            // wake up early when stop() sets BIT_CONNECTED for shutdown.
            EventBits_t bits = xEventGroupWaitBits(
                publisher_events_,
                BIT_CONNECTED,
                pdFALSE,        // don't clear
                pdFALSE,        // wait for any (we only have one bit)
                portMAX_DELAY);

            if (!publisher_running_) break;
            if (!(bits & BIT_CONNECTED)) continue;

            PublishItem item;
            if (xQueuePeek(publisher_queue_, &item, peek_timeout) != pdTRUE) {
                // Idle — loop and re-check connected/running state.
                continue;
            }

            // Lost connection while peeking? Re-check before publishing.
            if (!connected_ || !nats_) continue;

            relay_err_t err = RELAY_ERR_NOT_CONNECTED;
            const uint8_t* payload = publisher_pool_.data(item.slot);

            for (int attempt = 0; attempt <= RELAY_PUBLISH_RETRY_COUNT; attempt++) {
                if (!publisher_running_ || !connected_) break;

                // Underlying NATS publish; ack/timeout callbacks are async.
                // We treat the call returning as "submitted" — JetStream
                // ack-tracking happens in NATS internals. If the call itself
                // fails (no transport / network), we retry.
                if (nats_) {
                    nats_->jetstream_publish_binary(item.subject, payload, item.len,
                        [](NATS::msg msg) {
                            RELAY_LOGI("relay-pub", "JS ACK: %.*s", msg.size, msg.data);
                        },
                        []() {
                            RELAY_LOGE("relay-pub", "JS ACK TIMEOUT");
                        },
                        5000);
                    err = RELAY_OK;
                    break;
                }

                // Backoff: 100ms, 500ms, 2000ms (caps at index 2)
                static const uint32_t backoff_ms[3] = {100, 500, 2000};
                uint32_t delay = backoff_ms[attempt > 2 ? 2 : attempt];
                vTaskDelay(pdMS_TO_TICKS(delay));
            }

            // Pop the entry — success OR all retries exhausted.
            PublishItem dequeued;
            if (xQueueReceive(publisher_queue_, &dequeued, 0) == pdTRUE) {
                if (xSemaphoreTake(publisher_mutex_, portMAX_DELAY) == pdTRUE) {
                    publisher_pool_.release(dequeued.slot);
                    xSemaphoreGive(publisher_mutex_);
                }
            }

            if (err != RELAY_OK) {
                RELAY_LOGW(RELAY_LOG_TAG, "publish dropped after %d attempts: %s",
                           RELAY_PUBLISH_RETRY_COUNT + 1, item.subject);
            }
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

    relay_status_cb_t status_callbacks_[RELAY_MAX_STATUS_LISTENERS];
    size_t status_cb_count_;

    // ─── Async publisher state ─────────────────────────────────────
    SemaphoreHandle_t  publisher_mutex_;
    QueueHandle_t      publisher_queue_;
    EventGroupHandle_t publisher_events_;
    TaskHandle_t       publisher_task_handle_;
    relay::internal::PayloadPool publisher_pool_;
    volatile bool      publisher_running_;
    volatile bool      publisher_accepting_;
    TaskHandle_t       process_task_handle_;
    volatile bool      process_running_;
    // Serializes process() so it is safe to drive from more than one task:
    // process() can delete/recreate nats_ via the reconnect path, and a
    // concurrent process() on the old nats_ would be a use-after-free.
    SemaphoreHandle_t  process_mutex_;

    // Internal reconnect hook (RelayDevice → CommandManager/RpcManager rebind)
    reconnect_handler_t on_reconnect_handler_;
    void*               on_reconnect_user_data_;
};

// Static member definition
inline RelayTransport* RelayTransport::s_instance_ = nullptr;

#endif // RELAY_TRANSPORT_H
