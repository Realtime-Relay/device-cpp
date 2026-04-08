#ifndef RELAY_TELEMETRY_H
#define RELAY_TELEMETRY_H

#include <stdio.h>
#include <string.h>
#include <sys/time.h>
#include <esp_log.h>
#include "relay/types.h"
#include "relay/internal/subject_builder.h"
#include "cJSON.h"

class RelayTransport;

#if RELAY_ENABLE_TIME
#include "relay/time.h"
#endif

class TelemetryManager {
public:
    TelemetryManager(RelayTransport* transport
#if RELAY_ENABLE_TIME
        , TimeManager* time_mgr = nullptr
#endif
    ) : transport_(transport)
#if RELAY_ENABLE_TIME
      , time_mgr_(time_mgr)
#endif
    {}

    relay_err_t publish_number(const char* metric, double value);
    relay_err_t publish_string(const char* metric, const char* value);
    relay_err_t publish_bool(const char* metric, bool value);
    relay_err_t publish_json(const char* metric, const cJSON* json_value);

private:
    relay_err_t validate_metric(const char* metric, relay_field_type_t expected_type);
    relay_err_t publish_metric_bin(const char* metric, const uint8_t* data, size_t len);
    int64_t get_timestamp();

    RelayTransport* transport_;
#if RELAY_ENABLE_TIME
    TimeManager* time_mgr_;
#endif
};

#endif // RELAY_TELEMETRY_H
