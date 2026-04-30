#ifndef TEST_LOG_SUBJECT_H
#define TEST_LOG_SUBJECT_H

#include <esp_log.h>
#include "relay/internal/subject_builder.h"

// Reuses test counters and macros from test_subject_builder.h.

static void test_log_subject() {
    char buf[128];
    relay_err_t err;

    TEST("subject_log - info");
    err = relay::internal::subject_log(buf, sizeof(buf), "org1", "test", "dev1", "info");
    ASSERT_ERR(err, RELAY_OK, "info returns OK");
    ASSERT_EQ(buf, "org1.test.logs.dev1.info", "info subject correct");

    TEST("subject_log - warn");
    err = relay::internal::subject_log(buf, sizeof(buf), "org1", "test", "dev1", "warn");
    ASSERT_ERR(err, RELAY_OK, "warn returns OK");
    ASSERT_EQ(buf, "org1.test.logs.dev1.warn", "warn subject correct");

    TEST("subject_log - error");
    err = relay::internal::subject_log(buf, sizeof(buf), "org1", "production", "dev1", "error");
    ASSERT_ERR(err, RELAY_OK, "error returns OK");
    ASSERT_EQ(buf, "org1.production.logs.dev1.error", "error subject correct");

    TEST("subject_log - rejects unknown type");
    err = relay::internal::subject_log(buf, sizeof(buf), "org1", "test", "dev1", "debug");
    ASSERT_ERR(err, RELAY_ERR_VALIDATION, "'debug' rejected");

    err = relay::internal::subject_log(buf, sizeof(buf), "org1", "test", "dev1", "");
    ASSERT_ERR(err, RELAY_ERR_VALIDATION, "empty rejected");

    err = relay::internal::subject_log(buf, sizeof(buf), "org1", "test", "dev1", NULL);
    ASSERT_ERR(err, RELAY_ERR_VALIDATION, "null rejected");

    TEST("subject_log - small buffer");
    char tiny[8];
    err = relay::internal::subject_log(tiny, sizeof(tiny), "org1", "test", "dev1", "info");
    ASSERT_ERR(err, RELAY_ERR_VALIDATION, "truncation rejected");
}

#endif // TEST_LOG_SUBJECT_H
