# RelayX Device SDK for C++ (ESP32)

Official C++ SDK for connecting ESP32 IoT devices to the RelayX platform over NATS.

## Installation

Add the following to your project's `main/idf_component.yml`:

```yaml
dependencies:
  relayx/device-cpp: ">=0.1.0"
```

Then in your `main/CMakeLists.txt`:

```cmake
idf_component_register(
    SRCS "main.cpp"
    INCLUDE_DIRS "."
    REQUIRES device-cpp nvs_flash esp_wifi
)
```

The component manager will automatically pull `device-cpp` and all its dependencies when you run `idf.py build`.

Requires ESP-IDF v5.0+ (tested on v6.0).

## Quick Start

```cpp
#include "relay/device.h"
#include "cJSON.h"

relay_device_config_t config = {
    .api_key = "ey...",
    .secret  = "SUAXXXXX...",       // NKey seed
    .mode    = RELAY_MODE_PRODUCTION
};

RelayDevice* device = new RelayDevice(config);

device->connect();

// Publish telemetry
device->telemetry.publish_number("temperature", 22.5);

// Listen for RPC calls
device->rpc.listen("ping", [](relay_rpc_request_t* req) {
    cJSON* resp = cJSON_CreateObject();
    cJSON_AddBoolToObject(resp, "pong", true);
    req->respond(resp);

    cJSON_Delete(resp);
});

// Listen for commands
device->command.listen("reboot", [](const cJSON* data) {
    esp_restart();
});

while (true) {
    // your application logic here
    vTaskDelay(pdMS_TO_TICKS(1000));
}

device->disconnect();
```

## Configuration

```cpp
relay_device_config_t config = {
    .api_key = "...",   // API Key
    .secret  = "...",   // Secret
    .mode    = RELAY_MODE_PRODUCTION  // or RELAY_MODE_TEST
};
```

- **api_key**: Your API Key to connect to the RelayX network
- **secret**: Your Secret to connect to the RelayX network
- **mode**: `RELAY_MODE_PRODUCTION` for when device is in production mode. `RELAY_MODE_TEST` for when device is in test mode.

## Functionality

### Connection

```cpp
RelayDevice* device = new RelayDevice(config);

// Listen for connection status changes
device->connection.on_status([](relay_connection_status_t status) {
    switch (status) {
        case RELAY_STATUS_CONNECTED:    // Initial connection established
        case RELAY_STATUS_DISCONNECTED: // Connection lost
        case RELAY_STATUS_RECONNECTING: // Attempting to reconnect
        case RELAY_STATUS_RECONNECTED:  // Reconnection successful
    }
});

relay_err_t err = device->connect();
if (err != RELAY_OK) {
    // Handle error
}

while (true) {
    // your application logic here
    vTaskDelay(pdMS_TO_TICKS(1000));
}

device->disconnect();
```

The SDK automatically reconnects when the connection drops. Telemetry, events, and logs published while offline are queued in an internal buffer and flushed once the connection is back. RPC and command listeners you registered before the disconnect are re-bound automatically — you do not need to call `listen()` again after a reconnect.

### Telemetry

Fire-and-forget sensor data publishing. Readings are validated against the device schema fetched on connect.

```cpp
// Number
device->telemetry.publish_number("temperature", 22.5);

// String
device->telemetry.publish_string("status", "running");

// Boolean
device->telemetry.publish_bool("motor_on", true);

// JSON (pass a cJSON object - encoded as native msgpack, not stringified)
cJSON* obj = cJSON_CreateObject();
cJSON_AddNumberToObject(obj, "x", 1.0);
cJSON_AddNumberToObject(obj, "y", 2.0);
device->telemetry.publish_json("position", obj);

cJSON_Delete(obj);
```

Each reading is automatically timestamped using the server-synced SNTP clock. Payload format: `{value: <typed>, timestamp: <ms>}`.

If the device schema is loaded, the SDK validates that the metric name exists and the type matches. Unknown metrics or type mismatches return `RELAY_ERR_VALIDATION`. Schema fetch failure is non-fatal - validation is skipped.

### Remote Procedure Calls (RPC)

Register handlers for incoming RPC calls.

```cpp
device->rpc.listen("get_status", [](relay_rpc_request_t* req) {
    // req->payload contains the JSON request data
    cJSON* resp = cJSON_CreateObject();
    cJSON_AddNumberToObject(resp, "uptime", 12345);
    cJSON_AddNumberToObject(resp, "heap_free", esp_get_free_heap_size());
    req->respond(resp);

    cJSON_Delete(resp);
});

// Error response
device->rpc.listen("dangerous_op", [](relay_rpc_request_t* req) {
    cJSON* err = cJSON_CreateObject();
    cJSON_AddStringToObject(err, "message", "not allowed");
    req->error(err);

    cJSON_Delete(err);
});

// Unregister
device->rpc.off("get_status");
```

Registering a duplicate listener returns `RELAY_ERR_DUPLICATE_LISTENER`.

### Commands

One-way commands from server to device. Incoming msgpack payload is automatically decoded to `cJSON*`.

```cpp
device->command.listen("reboot", [](const cJSON* data) {
    // data is a decoded cJSON object (do NOT delete it)
    char* str = cJSON_PrintUnformatted(data);
    ESP_LOGI("app", "Reboot command: %s", str);
    free(str);
    esp_restart();
});

// Unregister
device->command.off("reboot");
```

### Config

Get and set device configuration on the server. Uses core NATS request/reply with one-shot callbacks.

```cpp
// Get config
device->config_mgr.get([](relay_err_t err, const char* data, size_t len) {
    if (err == RELAY_OK) {
        ESP_LOGI("app", "Config: %.*s", (int)len, data);
    }
});

// Set config
cJSON* new_config = cJSON_CreateObject();
cJSON_AddNumberToObject(new_config, "sample_rate", 10);
device->config_mgr.set(new_config, [](relay_err_t err) {
    if (err == RELAY_OK) {
        ESP_LOGI("app", "Config updated");
    }
});
cJSON_Delete(new_config);
```

### Events

Fire-and-forget event publishing of events (fault codes, etc)

```cpp
device->event.send_number("battery_low", 15.0);
device->event.send_string("alert", "door_opened");
device->event.send_bool("motion_detected", true);

cJSON* obj = cJSON_CreateObject();
cJSON_AddNumberToObject(obj, "lat", 37.7749);
cJSON_AddNumberToObject(obj, "lng", -122.4194);
device->event.send_json("location", obj);
cJSON_Delete(obj);
```

### Logs

Structured device logging with three levels (`info`, `warn`, `error`).
Each call is **printf-style C-variadic** — pass a `const char* fmt` and
its arguments. Values are formatted into a per-call stack buffer (caps
at `RELAY_LOG_ENTRY_MAX_LEN`, default 256 bytes; excess is truncated).

```cpp
device->log.info("device booted, heap=%u", (unsigned)esp_get_free_heap_size());
device->log.info("temperature reading %.2f", 22.5);
device->log.warn("disk usage above threshold (%d%%)", 87);
device->log.error("parse failed code=0x%04x", err_code);
```

Each call also mirrors to ESP-IDF's logger (`ESP_LOGI` / `ESP_LOGW` /
`ESP_LOGE` under tag `relay-log`) so you keep your normal serial-monitor
dev experience.

**Thread-safety**: safe to call from any FreeRTOS task. The mutex
that protects the publisher queue lives inside `RelayTransport`, so
producers across multiple tasks can call `device->log.*` concurrently
without external synchronization. **Not safe from ISRs** — `xSemaphoreTake`
from interrupt context is undefined behavior.

**Delivery**: each entry is queued on the transport's async publisher
(see [Async Publishing](#async-publishing) below). When offline, entries
accumulate in the queue and drain automatically on reconnect, subject
to backpressure (`DROP_OLDEST` by default).

**Timestamp**: pulled from `TimeManager::now()` — wallclock-ms once SNTP
syncs, milliseconds-since-boot before that. Pre-sync logs render as
1970-relative timestamps in the App SDK.

### Time

Uses ESP-IDF's built-in SNTP with `time.google.com`. System clock is set automatically on connect.

```cpp
// Automatically initialized on device->connect()

// Milliseconds since Unix epoch
int64_t ms = device->time.now();

// Seconds since Unix epoch
int64_t sec = device->time.now_seconds();
```

`time.now()` does NOT require an active connection - it uses the system clock.

### Over-the-Air Updates (OTA)

OTA is **opt-in and off by default** — it pulls heavier dependencies and needs an
OTA-capable partition table. Enable it before including the SDK:

```cpp
#define RELAY_ENABLE_OTA 1
#include "relay/device.h"
```

Requirements when enabled:
- A partition table with two app slots and an OTA data partition (`ota_0`,
  `ota_1`, `otadata`) plus an `nvs` partition (reboot-spanning state lives there).
- The OTA components (`app_update`, `esp_http_client`, `nvs_flash`,
  `esp_app_format`) — already listed by the SDK's `CMakeLists.txt`.

The SDK owns the download mechanics (presigned-URL fetch, streaming into the
inactive A/B partition, SHA-256 verify, HTTP Range resume) and the FIFO discovery
loop. **You own install** through four hooks. Register them *before* `connect()` —
the post-reboot verification of a freshly flashed image runs as soon as the SDK
starts and needs `on_post_install` in place.

```cpp
// Decide whether/where to download. Leave *out_partition NULL to let the SDK
// pick the inactive A/B slot. Return false to veto (unless job->force_download).
static bool on_download(const relay_ota_job_t* job, const esp_partition_t** out_partition) {
    (void)out_partition;            // NULL -> SDK default partition
    return true;
}

// Last gate before the reboot into the new image: stop motors, flush state,
// close files. Return false to veto (unless job->force_install).
static bool on_pre_install(const relay_ota_job_t* job) { 
    return true; 
}

// Apply the staged image. The default helper sets the boot partition and
// reboots; it does NOT return on success.
static void on_install(const relay_ota_job_t* job, const esp_partition_t* partition) {
    relay_ota_default_install(partition);
}

// Runs on the NEW image's first boot (partition state PENDING_VERIFY).
// Return true to commit, false to roll back to the previous image.
// Do a REAL health check here — returning true blindly defeats the rollback net.
static bool on_post_install(const relay_ota_job_t* job) {
    bool healthy = /* sensors reading? network up? critical init OK? */ true;
    return healthy;
}

// ...register before connect()
device->ota.on_download(on_download);
device->ota.on_pre_install(on_pre_install);
device->ota.on_install(on_install);
device->ota.on_post_install(on_post_install);

device->connect();

// Optional: ask "anything for me right now?" instead of waiting for the first
// poll. Discovery also fires on connect, on the >=30 min timer, and on every
// server push nudge.
device->ota.check();

// Progress snapshot (not a callback) — safe to read from your loop.
relay_ota_state_t st = device->ota.state();
if (st.phase != RELAY_OTA_IDLE) {
    ESP_LOGI(TAG, "OTA %d: %u/%u bytes (rollout=%s)",
             (int)st.phase, (unsigned)st.bytes_written,
             (unsigned)st.total_size, st.rollout_id);
}
```

Tune the discovery cadence with `RELAY_OTA_POLL_INTERVAL_MIN` (default 45, hard
floor 30). See `example/` for a complete, partition-table-included project.

## Error Handling

All SDK operations return `relay_err_t` error codes. No C++ exceptions.

| Error Code                     | Description                                                                  |
| ------------------------------ | ---------------------------------------------------------------------------- |
| `RELAY_OK`                     | Success                                                                      |
| `RELAY_ERR_BUFFERED`           | Deprecated. Kept for ABI compatibility, no longer returned by any API.       |
| `RELAY_ERR_NOT_CONNECTED`      | Operation requires active connection                                         |
| `RELAY_ERR_TIMEOUT`            | Request/reply timed out                                                      |
| `RELAY_ERR_VALIDATION`         | Invalid metric name, schema type mismatch, or bad subject token              |
| `RELAY_ERR_DUPLICATE_LISTENER` | Listener with this name already registered                                   |
| `RELAY_ERR_CONNECT_FAILED`     | NATS connection failed                                                       |
| `RELAY_ERR_PUBLISH_FAILED`     | JetStream publish failed                                                     |
| `RELAY_ERR_SUBSCRIBE_FAILED`   | Subscription creation failed                                                 |
| `RELAY_ERR_BUFFER_FULL`        | Publish queue full (only surfaced under `RELAY_PUBLISH_BACKPRESSURE=1`)      |
| `RELAY_ERR_INVALID_CONFIG`     | Missing required config fields                                               |
| `RELAY_ERR_PAYLOAD_TOO_LARGE`  | Message exceeds `RELAY_PUBLISH_PAYLOAD_SIZE`                                 |
| `RELAY_ERR_INTERNAL`           | SDK internal failure (e.g. RTOS primitive could not be allocated on connect) |

## Async Publishing

`telemetry.publish_*`, `event.send_*`, and `log.info/warn/error` do not publish synchronously. Each call:

1. Encodes the payload (msgpack).
2. Copies it into a fixed-size slot in a shared payload pool.
3. Posts a reference onto a single FreeRTOS queue.
4. Returns immediately.

A dedicated background task (`relay_publisher`) drains the queue and issues JetStream publishes. While offline, the task blocks on a connection event group; entries accumulate in the queue and flush automatically once the link comes back.

A second internal task (`relay_process`) owns the receive/dispatch cadence — pumping NATS, firing your callbacks, and handling reconnects. This is why you never call `process()` yourself; the SDK runs its own loop.

The shared queue is sized by `RELAY_PUBLISH_QUEUE_SIZE` (default 64 entries) with each slot up to `RELAY_PUBLISH_PAYLOAD_SIZE` bytes (default 512). When both fill, the default behavior is **drop-oldest** — the queue head is evicted to make room for the new entry, and the call returns `RELAY_OK`. Set `RELAY_PUBLISH_BACKPRESSURE=1` to switch to **drop-newest**, where new calls return `RELAY_ERR_BUFFER_FULL` when full and the existing queue is preserved.

Failed publishes are retried up to `RELAY_PUBLISH_RETRY_COUNT` times (default 3) with backoff 100/500/2000 ms. On `device->disconnect()` the SDK waits up to `RELAY_PUBLISH_DRAIN_TIMEOUT_MS` (default 2000 ms) for the queue to empty before tearing down.

The publisher infrastructure (queue, payload pool, task stack, sync primitives) costs roughly 48 KB of heap and is allocated once on the first successful `connect()`. It is reused across reconnects, so any backlog accumulated while offline is preserved. The `relay_process` task adds a separate ~16 KB stack (sized for the mbedTLS handshake — see Compile-Time Configuration).

`publish_async` is safe to call from any FreeRTOS task. It is **not** safe to call from an ISR.

## Offline Behavior

- **Telemetry, Events, and Logs**: Queued in the shared async publisher. Flushed automatically on reconnect.
- **RPC & Commands**: Listener identity (slot, callback, name) survives reconnects; the SDK re-issues NATS subscriptions for you.
- **Config**: Returns `RELAY_ERR_NOT_CONNECTED` when offline (uses request/reply, not the async path).
- **Publish returns**: `RELAY_OK` once enqueued — whether the wire is up or down.

## Compile-Time Configuration

Override any default before including `relay/device.h`:

```cpp
#define RELAY_LOG_LEVEL 0                 // 0=NONE, 1=ERROR, 2=WARN, 3=INFO (default), 4=DEBUG
#define RELAY_PUBLISH_QUEUE_SIZE 128      // Max queued publishes (default 64)
#define RELAY_PUBLISH_PAYLOAD_SIZE 1024   // Max bytes per queued payload (default 512)
#define RELAY_PUBLISH_BACKPRESSURE 1      // 0=drop oldest (default), 1=drop newest
#define RELAY_PUBLISH_RETRY_COUNT 5       // Per-publish retry attempts (default 3)
#define RELAY_RECONNECT_INTERVAL_MS 5000  // Reconnect attempt interval (default 3000)
#define RELAY_PROCESS_TASK_STACK_SIZE 16384  // relay_process task stack (default 16384)
#define RELAY_PUBLISH_TASK_STACK_SIZE 8192   // relay_publisher task stack (default 8192)
```

> **TLS task stacks:** `relay_process` runs the full mbedTLS handshake on every
> (re)connect, which is stack-heavy. The defaults (16384 / 8192) are sized for
> TLS — the older 4096 default overflows under load (a hardware "Stack
> protection fault" / `mcause 27` on RISC-V targets). Only lower these if you've
> measured headroom with `uxTaskGetStackHighWaterMark`.

Disable subsystems you don't need to save RAM:

```cpp
#define RELAY_ENABLE_EVENT 0
#define RELAY_ENABLE_COMMAND 0
#define RELAY_ENABLE_RPC 0
#define RELAY_ENABLE_CONFIG 0
```

Minimum required: `RELAY_ENABLE_TELEMETRY` + `RELAY_ENABLE_CONNECTION` (always on).

## Testing

```bash
cd test
idf.py set-target esp32
idf.py build && idf.py -p /dev/tty.usbserial-110 flash monitor
```

The test suite uses ESP-IDF's Unity framework and runs on-device. It covers all internal utilities (subject builder, payload pool, listener registry, msgpack encoder/decoder, JWT parser, callback dispatch) and integration tests against the live server.

## License

Apache-2.0
