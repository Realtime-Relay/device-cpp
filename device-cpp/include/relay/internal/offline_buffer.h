#ifndef RELAY_OFFLINE_BUFFER_H
#define RELAY_OFFLINE_BUFFER_H

#include <string.h>
#include "relay/types.h"

namespace relay {
namespace internal {

struct BufferEntry {
    char subject[RELAY_MAX_SUBJECT_LEN];
    char payload[RELAY_MAX_PAYLOAD_SIZE];
    size_t payload_len;
    bool occupied;
};

class OfflineBuffer {
public:
    OfflineBuffer() : head_(0), tail_(0), count_(0) {
        memset(entries_, 0, sizeof(entries_));
    }

    // Push a message. Drops oldest if full.
    relay_err_t push(const char* subject, const char* payload, size_t payload_len) {
        if (payload_len >= RELAY_MAX_PAYLOAD_SIZE) return RELAY_ERR_PAYLOAD_TOO_LARGE;
        if (strlen(subject) >= RELAY_MAX_SUBJECT_LEN) return RELAY_ERR_VALIDATION;

        relay_err_t ret = RELAY_OK;

        if (count_ == RELAY_OFFLINE_BUFFER_SIZE) {
            // Drop oldest
            tail_ = (tail_ + 1) % RELAY_OFFLINE_BUFFER_SIZE;
            count_--;
            ret = RELAY_ERR_BUFFER_FULL;
        }

        BufferEntry& e = entries_[head_];
        strncpy(e.subject, subject, RELAY_MAX_SUBJECT_LEN - 1);
        e.subject[RELAY_MAX_SUBJECT_LEN - 1] = '\0';
        memcpy(e.payload, payload, payload_len);
        e.payload[payload_len] = '\0';
        e.payload_len = payload_len;
        e.occupied = true;

        head_ = (head_ + 1) % RELAY_OFFLINE_BUFFER_SIZE;
        count_++;

        return ret;
    }

    // Pop oldest message. Returns false if empty.
    bool pop(const char** subject, const char** payload, size_t* payload_len) {
        if (count_ == 0) return false;

        BufferEntry& e = entries_[tail_];
        *subject = e.subject;
        *payload = e.payload;
        *payload_len = e.payload_len;

        e.occupied = false;
        tail_ = (tail_ + 1) % RELAY_OFFLINE_BUFFER_SIZE;
        count_--;
        return true;
    }

    size_t size() const { return count_; }
    bool empty() const { return count_ == 0; }

    void clear() {
        head_ = 0;
        tail_ = 0;
        count_ = 0;
        memset(entries_, 0, sizeof(entries_));
    }

private:
    BufferEntry entries_[RELAY_OFFLINE_BUFFER_SIZE];
    size_t head_;
    size_t tail_;
    size_t count_;
};

} // namespace internal
} // namespace relay

#endif // RELAY_OFFLINE_BUFFER_H
