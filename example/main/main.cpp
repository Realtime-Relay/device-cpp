/**
 * Relay Device SDK Example - ESP32
 *
 * Demonstrates all subsystems: connection, telemetry, events, commands,
 * RPC, and config using the RelayDevice high-level API.
 */

#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/event_groups.h"
#include "esp_system.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_log.h"
#include "nvs_flash.h"

#include "relay/device.h"
#include "cJSON.h"

static const char* TAG = "relay-example";

#define RELAY_ENABLE_TELEMETRY 1

// ============================================================================
// Configuration
// ============================================================================

#define WIFI_SSID  ""
#define WIFI_PASS  ""

// Reconnect-churn test toggle. Forces periodic WiFi drops so the SDK's
// reconnect path — the code the stack / use-after-free / publisher-stranding
// fixes touch — actually runs on the bench. The main loop below already calls
// device->process() (a second driver alongside the SDK's relay_process task),
// so with CHAOS_TEST on this also exercises the process() concurrency fix.
// Set to 0 for normal operation.
#define CHAOS_TEST 1

static const relay_device_config_t k_device_config = {
    .api_key = "",
    .secret  = "",
    .mode    = RELAY_MODE_PRODUCTION,
};

// ============================================================================
// WiFi
// ============================================================================

static EventGroupHandle_t wifi_event_group;
const int WIFI_CONNECTED_BIT = BIT0;
static bool wifi_auto_reconnect = true;

static void wifi_event_handler(void* arg, esp_event_base_t event_base,
                                int32_t event_id, void* event_data) {
    if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
    } else if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_DISCONNECTED) {
        if (wifi_auto_reconnect) {
            esp_wifi_connect();
        } else {
            ESP_LOGW(TAG, "WiFi disconnected (auto-reconnect disabled)");
        }
        xEventGroupClearBits(wifi_event_group, WIFI_CONNECTED_BIT);
    } else if (event_base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t* event = (ip_event_got_ip_t*) event_data;
        ESP_LOGI(TAG, "Got IP: " IPSTR, IP2STR(&event->ip_info.ip));
        xEventGroupSetBits(wifi_event_group, WIFI_CONNECTED_BIT);
    }
}

static void wifi_init(void) {
    wifi_event_group = xEventGroupCreate();
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_sta();
    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));

    esp_event_handler_instance_t id1, id2;
    ESP_ERROR_CHECK(esp_event_handler_instance_register(
        WIFI_EVENT, ESP_EVENT_ANY_ID, &wifi_event_handler, NULL, &id1));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(
        IP_EVENT, IP_EVENT_STA_GOT_IP, &wifi_event_handler, NULL, &id2));

    wifi_config_t wifi_config = {};
    strncpy((char*)wifi_config.sta.ssid, WIFI_SSID, sizeof(wifi_config.sta.ssid) - 1);
    strncpy((char*)wifi_config.sta.password, WIFI_PASS, sizeof(wifi_config.sta.password) - 1);
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wifi_config));
    ESP_ERROR_CHECK(esp_wifi_start());

    ESP_LOGI(TAG, "Connecting to WiFi...");
    xEventGroupWaitBits(wifi_event_group, WIFI_CONNECTED_BIT, false, true, portMAX_DELAY);
    ESP_LOGI(TAG, "WiFi connected");
}

// ============================================================================
// Main Application
// ============================================================================

static void device_task(void* params) {
    // Heap-allocate: RelayDevice contains large static buffers
    RelayDevice* device = new RelayDevice(k_device_config);

    // --- Connection status ---
    device->connection.on_status([](relay_connection_status_t status) {
        switch (status) {
            case RELAY_STATUS_CONNECTED:
                ESP_LOGI(TAG, "=== CONNECTION: CONNECTED ===");
                break;
            case RELAY_STATUS_DISCONNECTED:
                ESP_LOGW(TAG, "=== CONNECTION: DISCONNECTED ===");
                break;
            case RELAY_STATUS_RECONNECTING:
                ESP_LOGW(TAG, "=== CONNECTION: RECONNECTING ===");
                break;
            case RELAY_STATUS_RECONNECTED:
                ESP_LOGI(TAG, "=== CONNECTION: RECONNECTED ===");
                break;
            default:
                break;
        }
    });

    // --- Connect ---
    relay_err_t err = device->connect();
    if (err != RELAY_OK) {
        ESP_LOGE(TAG, "Connect failed: %d", err);
        delete device;
        vTaskDelete(NULL);
        return;
    }

#if RELAY_ENABLE_CONFIG
    // --- Test config.get() ---
    device->config_mgr.get([](relay_err_t err, const char* data, size_t len) {
        if (err == RELAY_OK) {
            ESP_LOGI(TAG, "Config GET response: %.*s", (int)len, data);
        } else {
            ESP_LOGE(TAG, "Config GET failed: %d", err);
        }
    });

    // --- Test config.set() ---
    cJSON* new_config = cJSON_CreateObject();
    cJSON_AddNumberToObject(new_config, "sample_rate", 10);
    cJSON_AddBoolToObject(new_config, "debug", true);
    device->config_mgr.set(new_config, [](relay_err_t err) {
        if (err == RELAY_OK) {
            ESP_LOGI(TAG, "Config SET success");
        } else {
            ESP_LOGE(TAG, "Config SET failed: %d", err);
        }
    });
    cJSON_Delete(new_config);
#endif

#if RELAY_ENABLE_COMMAND
    device->command.listen("reboot", [](const cJSON* data) {
        char* str = cJSON_PrintUnformatted(data);
        ESP_LOGI(TAG, "Command 'reboot': %s", str ? str : "null");
        free(str);
        esp_restart();
    });

    device->command.listen("set_interval", [](const cJSON* data) {
        char* str = cJSON_PrintUnformatted(data);
        ESP_LOGI(TAG, "Command 'set_interval': %s", str ? str : "null");
        free(str);
    });
#endif

#if RELAY_ENABLE_RPC
    device->rpc.listen("get_status", [](relay_rpc_request_t* req) {
        ESP_LOGI(TAG, "RPC 'get_status' called");
        cJSON* resp = cJSON_CreateObject();
        cJSON_AddNumberToObject(resp, "uptime", 12345);
        cJSON_AddNumberToObject(resp, "heap_free", esp_get_free_heap_size());
        req->respond(resp);
        cJSON_Delete(resp);
    });

    device->rpc.listen("ping", [](relay_rpc_request_t* req) {
        cJSON* resp = cJSON_CreateObject();
        cJSON_AddBoolToObject(resp, "pong", true);
        req->respond(resp);
        cJSON_Delete(resp);
    });
#endif

    // --- Main loop ---
    int counter = 0;
    while (true) {
        device->process();

#if RELAY_ENABLE_TELEMETRY
        // Publish electrical telemetry every 10 seconds. publish_number is
        // async — it queues onto the transport's publisher task and returns
        // immediately. Offline messages stay in the queue and drain on
        // reconnect (subject to RELAY_PUBLISH_QUEUE_SIZE backpressure).
        //
        // Each metric publishes independently, so a partial failure (e.g.
        // queue full mid-batch) shows up per-metric instead of dropping
        // the whole sample window.
        if (counter % 100 == 0) {
            float temperature = 20.0f + (float)(esp_random() % 100) / 10.0f;  // 20.0–29.9
            relay_err_t err = device->telemetry.publish_number("temperature", temperature);
            if (err == RELAY_OK)
                ESP_LOGI(TAG, "Telemetry queued: temperature=%.2f", temperature);
            else
                ESP_LOGE(TAG, "Telemetry queue failed (temperature): %d", err);
        }
#endif

// #if RELAY_ENABLE_EVENT
//         // Send 4 events with different types every 60 seconds
//         if (counter % 1000 == 0 && counter > 0) {
//             device->event.send_number("heartbeat_num", 42.0);
//             device->event.send_string("heartbeat_str", "alive");
//             device->event.send_bool("heartbeat_bool", true);
//             cJSON* obj = cJSON_CreateObject();
//             cJSON_AddNumberToObject(obj, "uptime", 12345);
//             cJSON_AddBoolToObject(obj, "ok", true);
//             device->event.send_json("heartbeat_json", obj);
//             cJSON_Delete(obj);
//         }
// #endif

#if RELAY_ENABLE_LOG
        // Periodic mixed-level logs — flushes every 5s or 15 entries.
        if (counter % 200 == 0) {
            // Watch these across the chaos churn:
            //  - heap / min_heap flat -> no leak across reconnects
            //  - relay_process_stack_free stays well above 0 -> the 16 KB
            //    stack holds the TLS handshake (no mcause=27 overflow)
            TaskHandle_t proc = xTaskGetHandle("relay_process");
            wifi_ap_record_t ap;
            // rssi in dBm when associated; 0 means "not associated right now"
            // (real RSSI is always negative) — handy during cage drops.
            int rssi = (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) ? ap.rssi : 0;
            device->log.info("heartbeat tick=%d heap=%u min_heap=%u relay_process_stack_free=%u rssi=%d",
                             counter,
                             (unsigned)esp_get_free_heap_size(),
                             (unsigned)esp_get_minimum_free_heap_size(),
                             proc ? (unsigned)uxTaskGetStackHighWaterMark(proc) : 0u,
                             rssi);
        }
        if (counter % 700 == 0 && counter > 0) {
            device->log.warn("disk usage above threshold (%d%%)",
                             80 + (int)(esp_random() % 20));
        }
        if (counter % 1500 == 0 && counter > 0) {
            device->log.error("simulated fault code=0x%04x",
                              (unsigned)(esp_random() & 0xFFFF));
        }
        // Burst test: trip the size-15 threshold.
        if (counter == 3000) {
            for (int i = 0; i < 18; i++) {
                device->log.info("burst entry %d", i);
            }
        }
#endif

        counter++;
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

#if CHAOS_TEST
// Forces a WiFi drop every 45s. wifi_event_handler re-associates automatically,
// which drives the SDK through disconnect -> reconnect (and the TLS handshake
// on the relay_process task) over and over — exercising all three fixes.
static void chaos_task(void* params) {
    while (true) {
        vTaskDelay(pdMS_TO_TICKS(45000));
        ESP_LOGW(TAG, "[CHAOS] forcing WiFi drop to exercise reconnect path");
        esp_wifi_disconnect();
    }
}
#endif

extern "C" void app_main(void) {
    ESP_LOGI(TAG, "Relay Device SDK Example");

    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);

    wifi_init();

    xTaskCreate(device_task, "device_task", 16384, NULL, 5, NULL);

#if CHAOS_TEST
    xTaskCreate(chaos_task, "chaos", 3072, NULL, 3, NULL);
#endif
}
