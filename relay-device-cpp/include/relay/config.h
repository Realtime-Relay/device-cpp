#ifndef RELAY_CONFIG_H
#define RELAY_CONFIG_H

#include <stdio.h>
#include "relay/types.h"
#include "relay/internal/subject_builder.h"
#include "cJSON.h"

class RelayTransport;

class ConfigManager {
public:
    ConfigManager(RelayTransport* transport) : transport_(transport) {}

    relay_err_t get(relay_config_get_cb_t callback);
    relay_err_t set(const cJSON* data, relay_config_set_cb_t callback);

private:
    RelayTransport* transport_;
};

#endif // RELAY_CONFIG_H
