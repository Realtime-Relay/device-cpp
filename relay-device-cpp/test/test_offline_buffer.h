#ifndef TEST_OFFLINE_BUFFER_H
#define TEST_OFFLINE_BUFFER_H

#include <esp_log.h>
#include "relay/internal/offline_buffer.h"

static void test_offline_buffer() {
    relay::internal::OfflineBuffer buf;

    TEST("offline_buffer - push and pop");
    relay_err_t err = buf.push("test.subject", "{\"val\":1}", 9);
    ASSERT_ERR(err, RELAY_OK, "push returns OK");
    ASSERT_ERR((int)buf.size(), 1, "size is 1");

    const char* subj;
    const char* payload;
    size_t len;
    bool got = buf.pop(&subj, &payload, &len);
    ASSERT_ERR(got ? RELAY_OK : RELAY_ERR_VALIDATION, RELAY_OK, "pop returns true");
    ASSERT_EQ(subj, "test.subject", "subject matches");
    ASSERT_EQ(payload, "{\"val\":1}", "payload matches");
    ASSERT_ERR((int)buf.size(), 0, "size is 0 after pop");

    TEST("offline_buffer - pop empty");
    got = buf.pop(&subj, &payload, &len);
    ASSERT_ERR(got ? RELAY_OK : RELAY_ERR_VALIDATION, RELAY_ERR_VALIDATION, "pop empty returns false");

    TEST("offline_buffer - overflow drops oldest");
    for (int i = 0; i < RELAY_OFFLINE_BUFFER_SIZE; i++) {
        char p[32];
        snprintf(p, sizeof(p), "{\"i\":%d}", i);
        buf.push("subj", p, strlen(p));
    }
    ASSERT_ERR((int)buf.size(), RELAY_OFFLINE_BUFFER_SIZE, "buffer full");

    // Push one more - should drop oldest
    err = buf.push("subj", "{\"i\":999}", 9);
    ASSERT_ERR(err, RELAY_ERR_BUFFER_FULL, "overflow returns BUFFER_FULL");
    ASSERT_ERR((int)buf.size(), RELAY_OFFLINE_BUFFER_SIZE, "size unchanged");

    // Pop should give second item (first was dropped)
    buf.pop(&subj, &payload, &len);
    ASSERT_EQ(payload, "{\"i\":1}", "oldest was dropped, got second");

    TEST("offline_buffer - clear");
    buf.clear();
    ASSERT_ERR((int)buf.size(), 0, "empty after clear");
}

#endif // TEST_OFFLINE_BUFFER_H
