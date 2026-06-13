#ifndef RELAY_TYPES_H
#define RELAY_TYPES_H

#include <stdint.h>
#include <stddef.h>
#include "errors.h"

// Compile-time feature flags with defaults
#ifndef RELAY_ENABLE_TELEMETRY
#define RELAY_ENABLE_TELEMETRY 1
#endif
#ifndef RELAY_ENABLE_CONNECTION
#define RELAY_ENABLE_CONNECTION 1
#endif
#ifndef RELAY_ENABLE_EVENT
#define RELAY_ENABLE_EVENT 1
#endif
#ifndef RELAY_ENABLE_COMMAND
#define RELAY_ENABLE_COMMAND 1
#endif
#ifndef RELAY_ENABLE_RPC
#define RELAY_ENABLE_RPC 1
#endif
#ifndef RELAY_ENABLE_CONFIG
#define RELAY_ENABLE_CONFIG 1
#endif
#ifndef RELAY_ENABLE_TIME
#define RELAY_ENABLE_TIME 1
#endif
#ifndef RELAY_ENABLE_LOG
#define RELAY_ENABLE_LOG 1
#endif
// OTA defaults OFF: it pulls heavier deps (app_update / esp_http_client) and
// requires an OTA-capable partition table (ota_0/ota_1/otadata). Opt in with
// -DRELAY_ENABLE_OTA=1 (and provide the partition table + NVS).
#ifndef RELAY_ENABLE_OTA
#define RELAY_ENABLE_OTA 0
#endif

// Buffer size defaults
#ifndef RELAY_MAX_SUBJECT_LEN
#define RELAY_MAX_SUBJECT_LEN 128
#endif
#ifndef RELAY_MAX_PAYLOAD_SIZE
#define RELAY_MAX_PAYLOAD_SIZE 512
#endif

// Async publisher (transport-level) — single shared queue + task that
// services log/telemetry/event publishes. See transport.h for design.
#ifndef RELAY_PUBLISH_QUEUE_SIZE
#define RELAY_PUBLISH_QUEUE_SIZE 64
#endif
#ifndef RELAY_PUBLISH_PAYLOAD_SIZE
#define RELAY_PUBLISH_PAYLOAD_SIZE RELAY_MAX_PAYLOAD_SIZE
#endif
#ifndef RELAY_PUBLISH_TASK_STACK_SIZE
// The publisher task runs mbedTLS record writes; 4096 overflows under TLS.
#define RELAY_PUBLISH_TASK_STACK_SIZE 8192
#endif
#ifndef RELAY_PUBLISH_TASK_PRIORITY
#define RELAY_PUBLISH_TASK_PRIORITY 1
#endif
#ifndef RELAY_PUBLISH_DRAIN_TIMEOUT_MS
#define RELAY_PUBLISH_DRAIN_TIMEOUT_MS 2000
#endif
#ifndef RELAY_PROCESS_TASK_STACK_SIZE
// The process task runs the full mbedTLS handshake during reconnects, which is
// stack-heavy. 4096/8192 overflow ("Stack protection fault" / mcause 27 on
// RISC-V) under TLS; 16384 holds the handshake with comfortable margin.
#define RELAY_PROCESS_TASK_STACK_SIZE 16384
#endif
#ifndef RELAY_PROCESS_TASK_PRIORITY
#define RELAY_PROCESS_TASK_PRIORITY 5
#endif
#ifndef RELAY_PROCESS_INTERVAL_MS
#define RELAY_PROCESS_INTERVAL_MS 20
#endif
#ifndef RELAY_PUBLISH_RETRY_COUNT
#define RELAY_PUBLISH_RETRY_COUNT 3
#endif
// Backpressure policy when both pool and queue are full.
//   0 = DROP_OLDEST (default — newest wins, oldest entry evicted from queue)
//   1 = DROP_NEWEST (incoming entry dropped, queue unchanged)
#ifndef RELAY_PUBLISH_BACKPRESSURE
#define RELAY_PUBLISH_BACKPRESSURE 0
#endif
#ifndef RELAY_MAX_SCHEMA_FIELDS
#define RELAY_MAX_SCHEMA_FIELDS 16
#endif
#ifndef RELAY_MAX_FIELD_NAME_LEN
#define RELAY_MAX_FIELD_NAME_LEN 32
#endif
#ifndef RELAY_MAX_COMMAND_LISTENERS
#define RELAY_MAX_COMMAND_LISTENERS 8
#endif
#ifndef RELAY_MAX_RPC_LISTENERS
#define RELAY_MAX_RPC_LISTENERS 8
#endif
#ifndef RELAY_MAX_STATUS_LISTENERS
#define RELAY_MAX_STATUS_LISTENERS 4
#endif
#ifndef RELAY_MAX_PENDING_REQUESTS
#define RELAY_MAX_PENDING_REQUESTS 4
#endif
#ifndef RELAY_REQUEST_TIMEOUT_MS
#define RELAY_REQUEST_TIMEOUT_MS 20000
#endif
#ifndef RELAY_CONFIG_MAX_SIZE
#define RELAY_CONFIG_MAX_SIZE 2048
#endif
#ifndef RELAY_MAX_RPC_RESPONSE_SIZE
#define RELAY_MAX_RPC_RESPONSE_SIZE 1024
#endif
#ifndef RELAY_MAX_ORG_ID_LEN
#define RELAY_MAX_ORG_ID_LEN 64
#endif
#ifndef RELAY_MAX_DEVICE_ID_LEN
#define RELAY_MAX_DEVICE_ID_LEN 64
#endif
#ifndef RELAY_MAX_ENV_LEN
#define RELAY_MAX_ENV_LEN 16
#endif

// SDK log level: 0=NONE, 1=ERROR, 2=WARN, 3=INFO (default), 4=DEBUG
#ifndef RELAY_LOG_LEVEL
#define RELAY_LOG_LEVEL 3
#endif

#if RELAY_LOG_LEVEL >= 4
#define RELAY_LOGD(tag, fmt, ...) ESP_LOGD(tag, fmt, ##__VA_ARGS__)
#else
#define RELAY_LOGD(tag, fmt, ...)
#endif
#if RELAY_LOG_LEVEL >= 3
#define RELAY_LOGI(tag, fmt, ...) ESP_LOGI(tag, fmt, ##__VA_ARGS__)
#else
#define RELAY_LOGI(tag, fmt, ...)
#endif
#if RELAY_LOG_LEVEL >= 2
#define RELAY_LOGW(tag, fmt, ...) ESP_LOGW(tag, fmt, ##__VA_ARGS__)
#else
#define RELAY_LOGW(tag, fmt, ...)
#endif
#if RELAY_LOG_LEVEL >= 1
#define RELAY_LOGE(tag, fmt, ...) ESP_LOGE(tag, fmt, ##__VA_ARGS__)
#else
#define RELAY_LOGE(tag, fmt, ...)
#endif

// Internal NATS endpoint
// #ifndef RELAY_NATS_URL
// #define RELAY_NATS_URL "wss://api.relay-x.io:4422"
// #endif

#ifndef RELAY_NATS_URL
#define RELAY_NATS_URL "ws://192.168.68.100:4422"
#endif

// TLS on the NATS transport. Default ON. Set to 0 for local development
// against a plain ws:// NATS server (no TLS).
#ifndef RELAY_NATS_TLS
#define RELAY_NATS_TLS 1
#endif

// NATS ping settings (fast disconnect detection)
#define NATS_PING_INTERVAL 500
#ifndef RELAY_MAX_OUTSTANDING_PINGS
#define RELAY_MAX_OUTSTANDING_PINGS 2
#endif
#ifndef RELAY_RECONNECT_INTERVAL_MS
#define RELAY_RECONNECT_INTERVAL_MS 3000
#endif

// Device configuration
typedef struct {
    const char* api_key;       // NATS JWT
    const char* secret;        // NKey seed
    relay_mode_t mode;
} relay_device_config_t;

// Schema
typedef struct {
    char name[RELAY_MAX_FIELD_NAME_LEN];
    relay_field_type_t type;
} relay_schema_field_t;

typedef struct {
    relay_schema_field_t fields[RELAY_MAX_SCHEMA_FIELDS];
    size_t count;
} relay_schema_t;

// Forward declare cJSON
struct cJSON;

// Callback types
typedef void (*relay_status_cb_t)(relay_connection_status_t status);
typedef void (*relay_data_cb_t)(const cJSON* data);  // Command callback - decoded msgpack
typedef void (*relay_config_get_cb_t)(relay_err_t err, const char* json_data, size_t len);
typedef void (*relay_config_set_cb_t)(relay_err_t err);

// Forward declare
class RelayTransport;

// RPC request (passed to RPC callbacks)
struct relay_rpc_request_t {
    const char* payload;       // JSON string from server
    size_t payload_len;
    const char* _reply_subject;
    RelayTransport* _transport;

    relay_err_t respond(const cJSON* data);
    relay_err_t error(const cJSON* data);
};

typedef void (*relay_rpc_cb_t)(relay_rpc_request_t* request);

#endif // RELAY_TYPES_H
