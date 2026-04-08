#ifndef TEST_SUBJECT_BUILDER_H
#define TEST_SUBJECT_BUILDER_H

#include <esp_log.h>
#include "relay/internal/subject_builder.h"

static int test_passed = 0;
static int test_failed = 0;

#define TEST(name) ESP_LOGI("test", "--- %s ---", name)
#define ASSERT_EQ(a, b, msg) do { \
    if (strcmp(a, b) == 0) { test_passed++; ESP_LOGI("test", "  PASS: %s", msg); } \
    else { test_failed++; ESP_LOGE("test", "  FAIL: %s (got '%s', expected '%s')", msg, a, b); } \
} while(0)
#define ASSERT_ERR(err, expected, msg) do { \
    if (err == expected) { test_passed++; ESP_LOGI("test", "  PASS: %s", msg); } \
    else { test_failed++; ESP_LOGE("test", "  FAIL: %s (got %d, expected %d)", msg, err, expected); } \
} while(0)

static void test_subject_builder() {
    char buf[128];

    TEST("subject_telemetry");
    relay_err_t err = relay::internal::subject_telemetry(buf, sizeof(buf), "org1", "production", "dev1", "temperature");
    ASSERT_ERR(err, RELAY_OK, "returns OK");
    ASSERT_EQ(buf, "org1.production.telemetry.dev1.temperature", "correct subject");

    TEST("subject_event");
    err = relay::internal::subject_event(buf, sizeof(buf), "org1", "production", "dev1", "boot");
    ASSERT_ERR(err, RELAY_OK, "returns OK");
    ASSERT_EQ(buf, "org1.production.event.dev1.boot", "correct subject");

    TEST("subject_command");
    err = relay::internal::subject_command(buf, sizeof(buf), "org1", "test", "dev1", "reboot");
    ASSERT_ERR(err, RELAY_OK, "returns OK");
    ASSERT_EQ(buf, "org1.test.command.queue.dev1.reboot", "correct subject");

    TEST("subject_rpc");
    err = relay::internal::subject_rpc(buf, sizeof(buf), "org1", "production", "dev1", "get_status");
    ASSERT_ERR(err, RELAY_OK, "returns OK");
    ASSERT_EQ(buf, "org1.production.command.rpc.dev1.get_status", "correct subject");

    TEST("subject_config_get");
    err = relay::internal::subject_config_get(buf, sizeof(buf), "org1");
    ASSERT_ERR(err, RELAY_OK, "returns OK");
    ASSERT_EQ(buf, "api.iot.devices.org1.sdk.config.get", "correct subject");

    TEST("subject_config_set");
    err = relay::internal::subject_config_set(buf, sizeof(buf), "org1");
    ASSERT_ERR(err, RELAY_OK, "returns OK");
    ASSERT_EQ(buf, "api.iot.devices.org1.sdk.config.update", "correct subject");

    TEST("subject_schema_get");
    err = relay::internal::subject_schema_get(buf, sizeof(buf), "org1");
    ASSERT_ERR(err, RELAY_OK, "returns OK");
    ASSERT_EQ(buf, "api.iot.devices.org1.sdk.schema.get", "correct subject");

    TEST("validate_token - valid");
    ASSERT_ERR(relay::internal::validate_token("temperature") ? RELAY_OK : RELAY_ERR_VALIDATION,
               RELAY_OK, "alphanumeric valid");
    ASSERT_ERR(relay::internal::validate_token("my_metric-1") ? RELAY_OK : RELAY_ERR_VALIDATION,
               RELAY_OK, "underscore and hyphen valid");

    TEST("validate_token - invalid");
    ASSERT_ERR(relay::internal::validate_token("bad.token") ? RELAY_OK : RELAY_ERR_VALIDATION,
               RELAY_ERR_VALIDATION, "dot rejected");
    ASSERT_ERR(relay::internal::validate_token("bad token") ? RELAY_OK : RELAY_ERR_VALIDATION,
               RELAY_ERR_VALIDATION, "space rejected");
    ASSERT_ERR(relay::internal::validate_token("") ? RELAY_OK : RELAY_ERR_VALIDATION,
               RELAY_ERR_VALIDATION, "empty rejected");
    ASSERT_ERR(relay::internal::validate_token(NULL) ? RELAY_OK : RELAY_ERR_VALIDATION,
               RELAY_ERR_VALIDATION, "null rejected");
}

#endif // TEST_SUBJECT_BUILDER_H
