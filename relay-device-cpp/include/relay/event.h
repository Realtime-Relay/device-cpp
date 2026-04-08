#ifndef RELAY_EVENT_H
#define RELAY_EVENT_H

#include <stdio.h>
#include "relay/types.h"
#include "relay/internal/subject_builder.h"
#include "cJSON.h"

class RelayTransport;

class TimeManager;

class EventManager {
public:
    EventManager(RelayTransport* transport
#if RELAY_ENABLE_TIME
        , TimeManager* time_mgr = nullptr
#endif
    ) : transport_(transport)
#if RELAY_ENABLE_TIME
      , time_mgr_(time_mgr)
#endif
    {}

    relay_err_t send_number(const char* event_name, double value);
    relay_err_t send_string(const char* event_name, const char* value);
    relay_err_t send_bool(const char* event_name, bool value);
    relay_err_t send_json(const char* event_name, const cJSON* json_value);

private:
    relay_err_t send_bin(const char* event_name, const uint8_t* data, size_t len);
    int64_t get_timestamp();

    RelayTransport* transport_;
#if RELAY_ENABLE_TIME
    TimeManager* time_mgr_;
#endif
};

#endif // RELAY_EVENT_H
