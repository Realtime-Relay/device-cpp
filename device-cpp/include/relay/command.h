#ifndef RELAY_COMMAND_H
#define RELAY_COMMAND_H

#include <esp_log.h>
#include "relay/types.h"
#include "relay/internal/subject_builder.h"
#include "relay/internal/listener_registry.h"

class RelayTransport;

class CommandManager {
public:
    CommandManager(RelayTransport* transport) : transport_(transport) {}

    relay_err_t listen(const char* name, relay_data_cb_t callback);
    relay_err_t off(const char* name);

    // Re-subscribe every previously-registered listener with the
    // (new) NATS connection. Called by RelayDevice on reconnect
    // because NATS subscriptions don't survive across connection
    // resets — they need to be re-registered against the new client.
    // The dispatch slot is preserved across reconnect (it's a static
    // table independent of NATS), so listener identity is stable.
    void rebind_all();

private:
    RelayTransport* transport_;
    relay::internal::ListenerRegistry<relay_data_cb_t, RELAY_MAX_COMMAND_LISTENERS> listeners_;
};

#endif // RELAY_COMMAND_H
