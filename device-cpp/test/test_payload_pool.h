#ifndef TEST_PAYLOAD_POOL_H
#define TEST_PAYLOAD_POOL_H

#include <esp_log.h>
#include "relay/internal/payload_pool.h"

// Reuses TEST / ASSERT_EQ / ASSERT_ERR / test_passed / test_failed
// from test_subject_builder.h.

static void test_payload_pool() {
    using relay::internal::PayloadPool;

    // Each test gets its own pool — these are stack-heavy (~33 KB each at
    // RELAY_PUBLISH_QUEUE_SIZE=64) so we scope tightly.

    {
        TEST("payload_pool - fresh pool reports empty");
        PayloadPool pool;
        ASSERT_ERR((int)pool.in_use(), 0, "in_use is 0");
        ASSERT_ERR((int)pool.capacity(), (int)PayloadPool::CAPACITY, "capacity matches");
        ASSERT_ERR(pool.full() ? 1 : 0, 0, "not full");
    }

    {
        TEST("payload_pool - acquire returns valid index, increments in_use");
        PayloadPool pool;
        uint8_t a = pool.acquire();
        ASSERT_ERR(a < PayloadPool::CAPACITY ? 1 : 0, 1, "index in range");
        ASSERT_ERR((int)pool.in_use(), 1, "in_use is 1");
        ASSERT_ERR(pool.data(a) != nullptr ? 1 : 0, 1, "data() returns non-null");
    }

    {
        TEST("payload_pool - acquire returns distinct indices");
        PayloadPool pool;
        uint8_t a = pool.acquire();
        uint8_t b = pool.acquire();
        uint8_t c = pool.acquire();
        ASSERT_ERR(a != b ? 1 : 0, 1, "a != b");
        ASSERT_ERR(b != c ? 1 : 0, 1, "b != c");
        ASSERT_ERR(a != c ? 1 : 0, 1, "a != c");
        ASSERT_ERR((int)pool.in_use(), 3, "in_use is 3");
    }

    {
        TEST("payload_pool - release restores slot to free-list");
        PayloadPool pool;
        uint8_t a = pool.acquire();
        ASSERT_ERR((int)pool.in_use(), 1, "in_use 1 after acquire");
        pool.release(a);
        ASSERT_ERR((int)pool.in_use(), 0, "in_use 0 after release");

        // Re-acquire should work (LIFO: same slot likely returned)
        uint8_t b = pool.acquire();
        ASSERT_ERR(b < PayloadPool::CAPACITY ? 1 : 0, 1, "re-acquire valid");
        ASSERT_ERR((int)pool.in_use(), 1, "in_use 1 after re-acquire");
    }

    {
        TEST("payload_pool - exhaust returns NONE");
        PayloadPool pool;
        for (size_t i = 0; i < PayloadPool::CAPACITY; i++) {
            uint8_t idx = pool.acquire();
            ASSERT_ERR(idx != PayloadPool::NONE ? 1 : 0, 1, "acquire while space remains");
        }
        ASSERT_ERR(pool.full() ? 1 : 0, 1, "pool reports full");
        ASSERT_ERR((int)pool.in_use(), (int)PayloadPool::CAPACITY, "in_use == capacity");

        uint8_t overflow = pool.acquire();
        ASSERT_ERR(overflow == PayloadPool::NONE ? 1 : 0, 1, "acquire on full returns NONE");
    }

    {
        TEST("payload_pool - data buffers are independent");
        PayloadPool pool;
        uint8_t a = pool.acquire();
        uint8_t b = pool.acquire();
        memset(pool.data(a), 0xAA, PayloadPool::SLOT_SIZE);
        memset(pool.data(b), 0xBB, PayloadPool::SLOT_SIZE);

        // Verify no spillover
        bool a_clean = (pool.data(a)[0] == 0xAA && pool.data(a)[PayloadPool::SLOT_SIZE - 1] == 0xAA);
        bool b_clean = (pool.data(b)[0] == 0xBB && pool.data(b)[PayloadPool::SLOT_SIZE - 1] == 0xBB);
        ASSERT_ERR(a_clean ? 1 : 0, 1, "slot a uncorrupted");
        ASSERT_ERR(b_clean ? 1 : 0, 1, "slot b uncorrupted");
    }

    {
        TEST("payload_pool - double-release is silently ignored");
        PayloadPool pool;
        uint8_t a = pool.acquire();
        pool.release(a);
        size_t before = pool.in_use();
        pool.release(a);  // double release — should not corrupt free-list
        ASSERT_ERR((int)pool.in_use(), (int)before, "double-release is no-op");
    }

    {
        TEST("payload_pool - release of NONE is silently ignored");
        PayloadPool pool;
        pool.release(PayloadPool::NONE);  // must not corrupt anything
        ASSERT_ERR((int)pool.in_use(), 0, "in_use unchanged");
    }

    {
        TEST("payload_pool - data(NONE) returns nullptr");
        PayloadPool pool;
        ASSERT_ERR(pool.data(PayloadPool::NONE) == nullptr ? 1 : 0, 1, "data(NONE) is null");
    }

    {
        TEST("payload_pool - exhaust then release one re-enables acquire");
        PayloadPool pool;
        uint8_t indices[PayloadPool::CAPACITY];
        for (size_t i = 0; i < PayloadPool::CAPACITY; i++) {
            indices[i] = pool.acquire();
        }
        ASSERT_ERR(pool.full() ? 1 : 0, 1, "full after exhaustion");

        pool.release(indices[5]);
        ASSERT_ERR(pool.full() ? 1 : 0, 0, "not full after release");

        uint8_t reacquired = pool.acquire();
        ASSERT_ERR(reacquired != PayloadPool::NONE ? 1 : 0, 1, "acquire after release succeeds");
    }
}

#endif  // TEST_PAYLOAD_POOL_H
