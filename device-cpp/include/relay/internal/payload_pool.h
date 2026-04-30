#ifndef RELAY_PAYLOAD_POOL_H
#define RELAY_PAYLOAD_POOL_H

#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include "relay/types.h"

namespace relay {
namespace internal {

// Fixed-size payload pool used by the transport's async publisher.
//
// Pre-allocates RELAY_PUBLISH_QUEUE_SIZE slots of RELAY_PUBLISH_PAYLOAD_SIZE
// bytes once at construction. Producers acquire a slot, copy their
// msgpack-encoded payload into it, and enqueue a reference {slot_idx, len}
// to the publisher queue. The publisher task releases the slot back to the
// pool after the publish completes (success or final-failure).
//
// Why a pool rather than malloc/free per entry:
//   - ESP32 heap fragments badly under high-frequency churn. Logs+telemetry
//     can hit hundreds of allocations/sec at peak, and after days of uptime
//     the largest free contiguous block can shrink below the size we need.
//     A fixed pool sidesteps this entirely — every slot is the same size,
//     allocated once at boot, returned to a free-list on release.
//   - Avoids the per-entry malloc/free overhead in the hot path.
//
// Concurrency: NOT internally synchronized. Caller (transport) holds a
// shared mutex around acquire() / release() to make producer + publisher
// access safe. Single-mutex MPSC keeps things simple and fast.
//
// Pool index type is uint8_t — fine up to 255 slots. Bump to uint16_t if
// RELAY_PUBLISH_QUEUE_SIZE > 255.
class PayloadPool {
public:
    static constexpr size_t CAPACITY = RELAY_PUBLISH_QUEUE_SIZE;
    static constexpr size_t SLOT_SIZE = RELAY_PUBLISH_PAYLOAD_SIZE;
    static constexpr uint8_t NONE = 0xFF;  // sentinel for "no slot"

    static_assert(CAPACITY <= 255, "PayloadPool: bump idx_t to uint16_t for >255 slots");

    PayloadPool() : free_count_(0) {
        // Free-list starts with all slots free, in reverse order so
        // acquire returns slot 0 first (nicer for debugging).
        for (size_t i = 0; i < CAPACITY; i++) {
            free_list_[i] = static_cast<uint8_t>(CAPACITY - 1 - i);
        }
        free_count_ = CAPACITY;
        memset(data_, 0, sizeof(data_));
    }

    // Returns a slot index in [0, CAPACITY) or NONE if pool is full.
    // Caller must hold the transport mutex.
    uint8_t acquire() {
        if (free_count_ == 0) return NONE;
        return free_list_[--free_count_];
    }

    // Returns slot to free-list. Idempotent? No — releasing twice is a bug.
    // Caller must hold the transport mutex.
    void release(uint8_t idx) {
        if (idx >= CAPACITY) return;          // defensive against NONE / bad idx
        if (free_count_ >= CAPACITY) return;  // double-release; refuse silently
        free_list_[free_count_++] = idx;
    }

    // Pointer to slot's data buffer. Caller writes up to SLOT_SIZE bytes.
    uint8_t* data(uint8_t idx) {
        if (idx >= CAPACITY) return nullptr;
        return data_[idx];
    }

    const uint8_t* data(uint8_t idx) const {
        if (idx >= CAPACITY) return nullptr;
        return data_[idx];
    }

    // Number of slots currently held by callers (acquired but not released).
    size_t in_use() const { return CAPACITY - free_count_; }

    // True if every slot is in use.
    bool full() const { return free_count_ == 0; }

    // Total slots (compile-time constant; provided for symmetry).
    size_t capacity() const { return CAPACITY; }

private:
    uint8_t  data_[CAPACITY][SLOT_SIZE];
    uint8_t  free_list_[CAPACITY];
    size_t   free_count_;
};

}  // namespace internal
}  // namespace relay

#endif  // RELAY_PAYLOAD_POOL_H
