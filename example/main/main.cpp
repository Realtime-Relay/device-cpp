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

#define WIFI_SSID      "Starlink Enhanced"
#define WIFI_PASS      "***REMOVED_WIFI_PASS***"

static const relay_device_config_t device_config = {
    .api_key   = "eyJ0eXAiOiJKV1QiLCJhbGciOiJlZDI1NTE5LW5rZXkifQ.eyJhdWQiOiJOQVRTIiwibmFtZSI6IjY5ZDYzZjFkY2QzZmY1Mjg1YmJhYzY1MCIsInN1YiI6IlVCUDdZNFEzSlpNSVFCQkE3STVWSUxSRFZJNVVUQjJUWUFUWFBDWVBLTUgyT0VVNjZVRk5IRlpPIiwibmF0cyI6eyJkYXRhIjotMSwicGF5bG9hZCI6LTEsInN1YnMiOi0xLCJwdWIiOnsiZGVueSI6WyI-Il19LCJzdWIiOnsiZGVueSI6WyI-Il19LCJvcmdfZGF0YSI6eyJvcmdfaWQiOiI2OWM3OWYzNDFmOGMyYmUxZWRmOWY0Y2UiLCJ2YWxpZGl0eV9rZXkiOiJmZmVlMDMyYi03NWZiLTQ0OWQtOGY0Ny0zYmM4MTdjYjQzZDkiLCJyb2xlIjoiREVWSUNFIiwiYXBpX2tleV9pZCI6IjY5ZDYzZjFkY2QzZmY1Mjg1YmJhYzY1MCIsImVudiI6InByb2R1Y3Rpb24iLCJpZGVudCI6ImVzcC10ZXN0In0sImlzc3Vlcl9hY2NvdW50IjoiQURFRUxRTTJQU0VTQ0xRM1dUNVRJWlAyNEFURUlJWTJTTlo0QkhMSjY1UU5DR0pMM1pKTlFRVUwiLCJ0eXBlIjoidXNlciIsInZlcnNpb24iOjJ9LCJpc3MiOiJBREVFTFFNMlBTRVNDTFEzV1Q1VElaUDI0QVRFSUlZMlNOWjRCSExKNjVRTkNHSkwzWkpOUVFVTCIsImlhdCI6MTc3NTY0ODU0MSwianRpIjoiVGkwcWc4YnczWW1jdVVCVVJxSDI5WURHbkF4WllnVy9kOWdQTjkvMGp2RGl0YWphU1dWNGN4TUhmU256T2lZejRvUHJVSHNubThTcVFOMnpyam5nM0E9PSJ9.8eDB_b_apu_uA3TvcWsf4lXQb0zYT83HsicWqb9eRvKFBufYbsHi4ePBYWFmjj08Vc3k5N0obXGjAXNypakUCw",
    .secret    = "SUAEG6TVUSYVIU47I72OXSABXK4NZRKSE3HBQWGYTJHOQ3XC45J5KW2KZE",
    .mode      = RELAY_MODE_PRODUCTION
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
    RelayDevice* device = new RelayDevice(device_config);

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
        // Publish telemetry every 10 seconds
        if (counter % 1000 == 0) {
            float temp = 20.0f + (float)(esp_random() % 100) / 10.0f;
            relay_err_t err = device->telemetry.publish_number("temperature", temp);
            if (err == RELAY_OK)
                ESP_LOGI(TAG, "Telemetry sent: temperature=%.1f", temp);
            else if (err == RELAY_ERR_BUFFERED)
                ESP_LOGW(TAG, "Telemetry buffered (offline): temperature=%.1f", temp);
            else
                ESP_LOGE(TAG, "Telemetry failed: %d", err);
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

        counter++;
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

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
}
