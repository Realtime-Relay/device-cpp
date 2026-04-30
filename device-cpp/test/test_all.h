#ifndef TEST_ALL_H
#define TEST_ALL_H

#include "test_subject_builder.h"
#include "test_log_subject.h"
#include "test_payload_pool.h"
#include "test_listener_registry.h"
#include "test_jwt_parser.h"

static void run_all_tests() {
    test_passed = 0;
    test_failed = 0;

    ESP_LOGI("test", "====================================");
    ESP_LOGI("test", "  Relay Device SDK - Unit Tests");
    ESP_LOGI("test", "====================================\n");

    ESP_LOGI("test", "== Subject Builder ==");
    test_subject_builder();

    ESP_LOGI("test", "\n== Subject Builder (log) ==");
    test_log_subject();

    ESP_LOGI("test", "\n== Payload Pool ==");
    test_payload_pool();

    ESP_LOGI("test", "\n== Listener Registry ==");
    test_listener_registry();

    ESP_LOGI("test", "\n== JWT Parser ==");
    test_jwt_parser();

    ESP_LOGI("test", "\n====================================");
    ESP_LOGI("test", "  Results: %d passed, %d failed", test_passed, test_failed);
    ESP_LOGI("test", "====================================");

    if (test_failed > 0) {
        ESP_LOGE("test", "TESTS FAILED");
    } else {
        ESP_LOGI("test", "ALL TESTS PASSED");
    }
}

#endif // TEST_ALL_H
