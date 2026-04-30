#ifndef RELAY_RPC_H
#define RELAY_RPC_H

#include <stdio.h>
#include <esp_log.h>
#include "relay/types.h"
#include "cJSON.h"
#include "relay/internal/subject_builder.h"
#include "relay/internal/listener_registry.h"

class RelayTransport;

class RpcManager {
public:
    RpcManager(RelayTransport* transport) : transport_(transport) {}

    relay_err_t listen(const char* name, relay_rpc_cb_t callback);
    relay_err_t off(const char* name);

    // See CommandManager::rebind_all — same purpose, RPC subjects.
    void rebind_all();

private:
    RelayTransport* transport_;
    relay::internal::ListenerRegistry<relay_rpc_cb_t, RELAY_MAX_RPC_LISTENERS> listeners_;
};

#endif // RELAY_RPC_H
