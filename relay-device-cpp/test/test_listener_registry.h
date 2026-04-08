#ifndef TEST_LISTENER_REGISTRY_H
#define TEST_LISTENER_REGISTRY_H

#include <esp_log.h>
#include "relay/internal/listener_registry.h"

static void dummy_cb(const char*, size_t) {}
static void dummy_cb2(const char*, size_t) {}

static void test_listener_registry() {
    relay::internal::ListenerRegistry<relay_data_cb_t, 4> reg;

    TEST("listener_registry - add");
    relay_err_t err = reg.add("cmd1", dummy_cb);
    ASSERT_ERR(err, RELAY_OK, "add first listener");
    ASSERT_ERR((int)reg.size(), 1, "size is 1");

    TEST("listener_registry - duplicate rejected");
    err = reg.add("cmd1", dummy_cb2);
    ASSERT_ERR(err, RELAY_ERR_DUPLICATE_LISTENER, "duplicate rejected");

    TEST("listener_registry - find");
    auto found = reg.find("cmd1");
    ASSERT_ERR(found == dummy_cb ? RELAY_OK : RELAY_ERR_VALIDATION, RELAY_OK, "found correct callback");
    found = reg.find("nonexistent");
    ASSERT_ERR(found == nullptr ? RELAY_OK : RELAY_ERR_VALIDATION, RELAY_OK, "not found returns null");

    TEST("listener_registry - remove");
    err = reg.remove("cmd1");
    ASSERT_ERR(err, RELAY_OK, "remove succeeds");
    ASSERT_ERR((int)reg.size(), 0, "size is 0");

    TEST("listener_registry - remove nonexistent");
    err = reg.remove("nope");
    ASSERT_ERR(err, RELAY_ERR_VALIDATION, "remove nonexistent fails");

    TEST("listener_registry - re-add after remove");
    err = reg.add("cmd1", dummy_cb);
    ASSERT_ERR(err, RELAY_OK, "re-add after remove works");

    TEST("listener_registry - capacity limit");
    reg.add("cmd2", dummy_cb);
    reg.add("cmd3", dummy_cb);
    reg.add("cmd4", dummy_cb);
    err = reg.add("cmd5", dummy_cb);
    ASSERT_ERR(err, RELAY_ERR_BUFFER_FULL, "5th listener rejected (capacity 4)");
}

#endif // TEST_LISTENER_REGISTRY_H
