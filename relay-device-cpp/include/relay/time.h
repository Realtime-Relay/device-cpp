#ifndef RELAY_TIME_H
#define RELAY_TIME_H

#include <sys/time.h>
#include "esp_sntp.h"
#include <esp_log.h>
#include "relay/types.h"

class TimeManager {
public:
    TimeManager() : initialized_(false) {}

    relay_err_t init() {
        if (initialized_) return RELAY_OK;

        esp_sntp_setoperatingmode(ESP_SNTP_OPMODE_POLL);
        esp_sntp_setservername(0, "time.google.com");
        esp_sntp_init();

        initialized_ = true;
        RELAY_LOGI("relay-time", "SNTP initialized (time.google.com)");
        return RELAY_OK;
    }

    // Current time in milliseconds since Unix epoch
    int64_t now() const {
        struct timeval tv;
        gettimeofday(&tv, NULL);
        return (int64_t)tv.tv_sec * 1000LL + (int64_t)tv.tv_usec / 1000LL;
    }

    // Current time in seconds since Unix epoch
    int64_t now_seconds() const {
        struct timeval tv;
        gettimeofday(&tv, NULL);
        return (int64_t)tv.tv_sec;
    }

private:
    bool initialized_;
};

#endif // RELAY_TIME_H
