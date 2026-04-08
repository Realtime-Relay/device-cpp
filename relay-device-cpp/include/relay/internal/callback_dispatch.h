#ifndef RELAY_CALLBACK_DISPATCH_H
#define RELAY_CALLBACK_DISPATCH_H

/**
 * Static callback dispatch table.
 *
 * Problem: espidf-nats uses C function pointers (sub_cb = void(*)(nats_msg_t))
 * which can't capture state. But we need to route incoming messages to
 * user-provided callbacks stored in a registry.
 *
 * Solution: A fixed set of static trampoline functions, each with a unique
 * index baked in at compile time. When we subscribe, we pick the next free
 * slot, store the user callback, and pass the corresponding trampoline
 * to espidf-nats.
 *
 * Supports up to RELAY_MAX_DISPATCH_SLOTS (default 16) concurrent subscriptions.
 */

#include <string.h>
#include <esp_log.h>
#include "espidf_nats.h"
#include "relay/types.h"
#include "relay/internal/msgpack_to_json.h"

#ifndef RELAY_MAX_DISPATCH_SLOTS
#define RELAY_MAX_DISPATCH_SLOTS 16
#endif

namespace relay {
namespace internal {

// Slot types
enum DispatchType {
    DISPATCH_NONE = 0,
    DISPATCH_DATA,   // relay_data_cb_t: void(*)(const char*, size_t)
    DISPATCH_RPC     // relay_rpc_cb_t: void(*)(relay_rpc_request_t*)
};

struct DispatchSlot {
    DispatchType type;
    relay_data_cb_t data_cb;
    relay_rpc_cb_t rpc_cb;
    class RelayTransport* transport;  // for RPC respond/error
    bool active;
};

// Global dispatch table
static DispatchSlot g_dispatch_slots[RELAY_MAX_DISPATCH_SLOTS] = {};

// Generate indexed trampoline functions using a macro
#define DISPATCH_TRAMPOLINE(N) \
    static void dispatch_trampoline_##N(nats_msg_t msg) { \
        DispatchSlot& slot = g_dispatch_slots[N]; \
        if (!slot.active) return; \
        if (slot.type == DISPATCH_DATA && slot.data_cb) { \
            /* Decode msgpack payload to cJSON */ \
            cJSON* decoded = relay::internal::MsgpackToJson::decode( \
                (const uint8_t*)msg.data, msg.size); \
            slot.data_cb(decoded); \
            if (decoded) cJSON_Delete(decoded); \
        } else if (slot.type == DISPATCH_RPC && slot.rpc_cb) { \
            relay_rpc_request_t req; \
            req.payload = msg.data; \
            req.payload_len = msg.size; \
            req._reply_subject = msg.reply; \
            req._transport = slot.transport; \
            slot.rpc_cb(&req); \
        } \
    }

DISPATCH_TRAMPOLINE(0)
DISPATCH_TRAMPOLINE(1)
DISPATCH_TRAMPOLINE(2)
DISPATCH_TRAMPOLINE(3)
DISPATCH_TRAMPOLINE(4)
DISPATCH_TRAMPOLINE(5)
DISPATCH_TRAMPOLINE(6)
DISPATCH_TRAMPOLINE(7)
DISPATCH_TRAMPOLINE(8)
DISPATCH_TRAMPOLINE(9)
DISPATCH_TRAMPOLINE(10)
DISPATCH_TRAMPOLINE(11)
DISPATCH_TRAMPOLINE(12)
DISPATCH_TRAMPOLINE(13)
DISPATCH_TRAMPOLINE(14)
DISPATCH_TRAMPOLINE(15)

static sub_cb g_trampoline_table[RELAY_MAX_DISPATCH_SLOTS] = {
    dispatch_trampoline_0, dispatch_trampoline_1, dispatch_trampoline_2, dispatch_trampoline_3,
    dispatch_trampoline_4, dispatch_trampoline_5, dispatch_trampoline_6, dispatch_trampoline_7,
    dispatch_trampoline_8, dispatch_trampoline_9, dispatch_trampoline_10, dispatch_trampoline_11,
    dispatch_trampoline_12, dispatch_trampoline_13, dispatch_trampoline_14, dispatch_trampoline_15
};

// Allocate a dispatch slot for a data callback (commands)
static int dispatch_alloc_data(relay_data_cb_t cb) {
    for (int i = 0; i < RELAY_MAX_DISPATCH_SLOTS; i++) {
        if (!g_dispatch_slots[i].active) {
            g_dispatch_slots[i].type = DISPATCH_DATA;
            g_dispatch_slots[i].data_cb = cb;
            g_dispatch_slots[i].rpc_cb = nullptr;
            g_dispatch_slots[i].transport = nullptr;
            g_dispatch_slots[i].active = true;
            return i;
        }
    }
    return -1; // no free slots
}

// Allocate a dispatch slot for an RPC callback
static int dispatch_alloc_rpc(relay_rpc_cb_t cb, RelayTransport* transport) {
    for (int i = 0; i < RELAY_MAX_DISPATCH_SLOTS; i++) {
        if (!g_dispatch_slots[i].active) {
            g_dispatch_slots[i].type = DISPATCH_RPC;
            g_dispatch_slots[i].data_cb = nullptr;
            g_dispatch_slots[i].rpc_cb = cb;
            g_dispatch_slots[i].transport = transport;
            g_dispatch_slots[i].active = true;
            return i;
        }
    }
    return -1;
}

// Free a dispatch slot
static void dispatch_free(int slot) {
    if (slot >= 0 && slot < RELAY_MAX_DISPATCH_SLOTS) {
        memset(&g_dispatch_slots[slot], 0, sizeof(DispatchSlot));
    }
}

// Get the trampoline function for a slot
static sub_cb dispatch_get_trampoline(int slot) {
    if (slot >= 0 && slot < RELAY_MAX_DISPATCH_SLOTS) {
        return g_trampoline_table[slot];
    }
    return nullptr;
}

} // namespace internal
} // namespace relay

#endif // RELAY_CALLBACK_DISPATCH_H
