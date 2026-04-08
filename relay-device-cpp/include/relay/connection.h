#ifndef RELAY_CONNECTION_H
#define RELAY_CONNECTION_H

#include "relay/types.h"

class RelayTransport;

class ConnectionManager {
public:
    ConnectionManager(RelayTransport* transport) : transport_(transport) {}

    relay_err_t on_status(relay_status_cb_t callback);
    bool is_connected() const;

private:
    RelayTransport* transport_;
};

// Inline implementations (after RelayTransport is fully defined)
// These are in device.h which includes transport.h first

#endif // RELAY_CONNECTION_H
