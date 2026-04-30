#ifndef RELAY_LISTENER_REGISTRY_H
#define RELAY_LISTENER_REGISTRY_H

#include <string.h>
#include "relay/types.h"

namespace relay {
namespace internal {

template<typename CallbackT, size_t MaxListeners>
class ListenerRegistry {
public:
    ListenerRegistry() : count_(0) {
        memset(entries_, 0, sizeof(entries_));
    }

    relay_err_t add(const char* name, CallbackT callback, int subscription_id = -1) {
        if (!name || !callback) return RELAY_ERR_VALIDATION;

        // Check for duplicate
        for (size_t i = 0; i < count_; i++) {
            if (entries_[i].active && strcmp(entries_[i].name, name) == 0) {
                return RELAY_ERR_DUPLICATE_LISTENER;
            }
        }

        // Find empty slot
        for (size_t i = 0; i < MaxListeners; i++) {
            if (!entries_[i].active) {
                strncpy(entries_[i].name, name, RELAY_MAX_FIELD_NAME_LEN - 1);
                entries_[i].name[RELAY_MAX_FIELD_NAME_LEN - 1] = '\0';
                entries_[i].callback = callback;
                entries_[i].subscription_id = subscription_id;
                entries_[i].active = true;
                if (i >= count_) count_ = i + 1;
                return RELAY_OK;
            }
        }

        return RELAY_ERR_BUFFER_FULL;
    }

    relay_err_t remove(const char* name, int* subscription_id = nullptr) {
        for (size_t i = 0; i < count_; i++) {
            if (entries_[i].active && strcmp(entries_[i].name, name) == 0) {
                if (subscription_id) *subscription_id = entries_[i].subscription_id;
                entries_[i].active = false;
                entries_[i].name[0] = '\0';
                entries_[i].callback = nullptr;
                return RELAY_OK;
            }
        }
        return RELAY_ERR_VALIDATION;
    }

    CallbackT find(const char* name) const {
        for (size_t i = 0; i < count_; i++) {
            if (entries_[i].active && strcmp(entries_[i].name, name) == 0) {
                return entries_[i].callback;
            }
        }
        return nullptr;
    }

    size_t size() const {
        size_t n = 0;
        for (size_t i = 0; i < count_; i++) {
            if (entries_[i].active) n++;
        }
        return n;
    }

    // Iterate active entries in registration order. `fn` receives
    // (name, callback, subscription_id). Used by managers to rebind
    // NATS subscriptions after reconnect. Templated so callers can
    // pass lambdas with captures without function-pointer plumbing.
    template<typename Fn>
    void for_each_active(Fn fn) const {
        for (size_t i = 0; i < count_; i++) {
            if (entries_[i].active) {
                fn(entries_[i].name, entries_[i].callback, entries_[i].subscription_id);
            }
        }
    }

private:
    struct Entry {
        char name[RELAY_MAX_FIELD_NAME_LEN];
        CallbackT callback;
        int subscription_id;
        bool active;
    };

    Entry entries_[MaxListeners];
    size_t count_;
};

} // namespace internal
} // namespace relay

#endif // RELAY_LISTENER_REGISTRY_H
