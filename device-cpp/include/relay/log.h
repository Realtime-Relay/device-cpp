#ifndef RELAY_LOG_H
#define RELAY_LOG_H

#include <stdint.h>
#include <stdarg.h>
#include <stdio.h>
#include <atomic>
#include "relay/types.h"

#ifndef RELAY_LOG_ENTRY_MAX_LEN
#define RELAY_LOG_ENTRY_MAX_LEN 256
#endif

class RelayTransport;
#if RELAY_ENABLE_TIME
class TimeManager;
#endif

enum relay_log_level_t : uint8_t {
    RELAY_LOG_INFO  = 0,
    RELAY_LOG_WARN  = 1,
    RELAY_LOG_ERROR = 2,
};

// Thin façade over RelayTransport::publish_async.
//
// Each info/warn/error call:
//   1. Mirrors the message to the local ESP-IDF logger (RELAY_LOGI/W/E).
//   2. Formats {type, timestamp, data} into a msgpack payload.
//   3. Hands it to the transport's async publisher.
//
// No per-LogManager buffering, debounce, or tick — the transport's
// shared queue + publisher task handle ordering, retry, and offline
// buffering for logs/telemetry/events together.
//
// Thread-safety: safe to call from any FreeRTOS task. Mutex protection
// lives inside transport_->publish_async. NOT safe from ISRs.
//
// Timestamp semantics: TimeManager::now() returns wallclock-ms once
// SNTP has synced, otherwise milliseconds-since-boot (gettimeofday
// reads from a timeval that starts at 0 + monotonically increments
// until settimeofday). Pre-sync logs render as 1970-relative timestamps
// in the App SDK — accepted trade-off for simplicity.
class LogManager {
public:
    LogManager(RelayTransport* transport
#if RELAY_ENABLE_TIME
        , TimeManager* time_mgr = nullptr
#endif
    ) : transport_(transport)
#if RELAY_ENABLE_TIME
      , time_mgr_(time_mgr)
#endif
    {}

    // Public API: printf-style. Args are formatted into a fixed-size
    // per-call stack buffer (RELAY_LOG_ENTRY_MAX_LEN); excess truncated.
    void info(const char* fmt, ...);
    void warn(const char* fmt, ...);
    void error(const char* fmt, ...);

private:
    void log_va(relay_log_level_t level, const char* fmt, va_list args);
    int64_t wallclock_ms() const;

    RelayTransport* transport_;
#if RELAY_ENABLE_TIME
    TimeManager* time_mgr_;
#endif

    // Monotonic ms timestamp — wallclock_ms() returns ms-resolution, so
    // back-to-back logs in the same ms would collide on the Influx row key
    // and overwrite each other. Force strictly increasing timestamps. Atomic
    // because info()/warn()/error() are safe to call from any FreeRTOS task.
    mutable std::atomic<int64_t> last_timestamp_{0};
};

#endif // RELAY_LOG_H
