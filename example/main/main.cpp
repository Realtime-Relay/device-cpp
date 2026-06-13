/**
 * Relay Device SDK — OTA-only example (ESP32).
 *
 * Demonstrates firmware OTA end to end: register the four lifecycle hooks,
 * connect, and let the SDK drive discovery (immediate push + authoritative
 * job.poll) and the download. The user owns only the install decisions, via
 * the hooks:
 *
 *   on_download     -> whether/where to download (and quiesce app if needed)
 *   on_pre_install  -> last gate before reboot (stop work, flush state)
 *   on_install      -> apply the staged image (default: set boot + reboot)
 *   on_post_install -> health check on the NEW image's first boot
 *                      (true = commit, false = roll back)
 *
 * Prerequisites (set in sdkconfig.defaults):
 *   - Two-OTA partition table: ota_0 / ota_1 / otadata
 *   - Bootloader app rollback: CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y
 *     (so a crash-looping new image is auto-reverted by the bootloader)
 *
 * Dedup is driven by the running app version (esp_app_desc_t.version) — set it
 * via the project version so the engine's "already on this firmware" check
 * works. The version is shown in the boot logs.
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
#include "driver/gpio.h"
#include "esp_app_desc.h"     // esp_app_get_description() -> running version
#include "esp_ota_ops.h"      // esp_ota_get_running_partition() -> A/B slot

// OTA-only build: enable OTA, disable every other subsystem. These MUST be
// defined before including relay/device.h — they gate the header includes.
#define RELAY_ENABLE_OTA        1
#define RELAY_ENABLE_TELEMETRY  0
#define RELAY_ENABLE_EVENT      0
#define RELAY_ENABLE_COMMAND    0
#define RELAY_ENABLE_RPC        0
#define RELAY_ENABLE_CONFIG     0
#define RELAY_ENABLE_LOG        0
#define RELAY_ENABLE_TIME       0   // only needed for the maintenance_window apply mode

#include "relay/device.h"

static const char* TAG = "relay-ota-example";

// ============================================================================
// Configuration
// ============================================================================

#define WIFI_SSID  "Starlink Enhanced"
#define WIFI_PASS  "preetham.1964"

static const relay_device_config_t k_device_config = {
    .api_key = "eyJ0eXAiOiJKV1QiLCJhbGciOiJlZDI1NTE5LW5rZXkifQ.eyJhdWQiOiJOQVRTIiwibmFtZSI6IjZhMmQ4YWEwYzgxZDcxNzg5YWVkNjQ1YyIsInN1YiI6IlVBSUpMSjZRNEdGUURFWk9JNTZNVkc1TTc0U0tKV1pZQk5IV0FJS0tNN082QlROTFdTWDdWREE1IiwibmF0cyI6eyJkYXRhIjotMSwicGF5bG9hZCI6LTEsInN1YnMiOi0xLCJwdWIiOnsiZGVueSI6WyI-Il19LCJzdWIiOnsiZGVueSI6WyI-Il19LCJvcmdfZGF0YSI6eyJvcmdfaWQiOiI2OWYyNDc1YTFjZjViYTA1YmI4ZGM5YWYiLCJ2YWxpZGl0eV9rZXkiOiI5YTlhNmYyNy03ZjZkLTQ2MjctYTU0MS00YjExNTE1NjFhN2IiLCJyb2xlIjoiREVWSUNFIiwiYXBpX2tleV9pZCI6IjZhMmQ4YWEwYzgxZDcxNzg5YWVkNjQ1YyIsImVudiI6InByb2R1Y3Rpb24iLCJpZGVudCI6InMtNCJ9LCJpc3N1ZXJfYWNjb3VudCI6IkFCU0o0RUpMSEUzRDZRT0pONFNWR0M3UUNQN0RCU0hITkJOM09PNVA1SVA1UU9KTEpJN05YT0VWIiwidHlwZSI6InVzZXIiLCJ2ZXJzaW9uIjoyfSwiaXNzIjoiQUJTSjRFSkxIRTNENlFPSk40U1ZHQzdRQ1A3REJTSEhOQk4zT081UDVJUDVRT0pMSkk3TlhPRVYiLCJpYXQiOjE3ODEzNjk1MDUsImp0aSI6InJ1Z21MUm92dnA0aGtTOFQ0YVJPZHJYeC9zWUY4RCtPcnBPK052UGtKWkcrQjVQdVNZdkljWWNoU2tIQTRvbVR0aG9PR090cmlDaE4wN3dDblZranpnPT0ifQ.d3jJ0CllUQ5Csykjf8XgJXvDbw9aj86F2Pm6_deIFYxhYnUUqFzEVqyP7N-st-snURAZjtriIp3_JsOH_XhIAg",   // device NATS JWT
    .secret  = "SUAI4MPKKMNG5QLR3BZ2NLJJITYEQHPCWO7I2MV2UQOTXLDXCKMUJOK7JA",   // device NKey seed
    .mode    = RELAY_MODE_PRODUCTION,
};

// ============================================================================
// WiFi
// ============================================================================

static EventGroupHandle_t wifi_event_group;
const int WIFI_CONNECTED_BIT = BIT0;

static void wifi_event_handler(void* arg, esp_event_base_t event_base,
                                int32_t event_id, void* event_data) {
    if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
    } else if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_DISCONNECTED) {
        esp_wifi_connect();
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
// OTA hooks
// ============================================================================

// Decide whether/where to download. Leave *out_partition NULL to let the SDK
// pick esp_ota_get_next_update_partition() (the inactive A/B slot). Return
// false to veto (overridden by job->force_download).
static bool ota_on_download(const relay_ota_job_t* job, const esp_partition_t** out_partition) {
    (void)out_partition;  // NULL -> SDK default partition
    ESP_LOGI(TAG, "OTA download: rollout=%s name=%s version=%s size=%u",
             job->rollout_id, job->name, job->version, (unsigned)job->size);
    // No-PSRAM tip: quiesce heavy worker tasks here to free heap + flash
    // bandwidth for the TLS download, and re-enable them in on_post_install.
    return true;
}

// Last gate before the reboot into the new image. Stop motors, flush state,
// close files. Return false to veto (overridden by job->force_install).
static bool ota_on_pre_install(const relay_ota_job_t* job) {
    ESP_LOGI(TAG, "OTA pre-install: rollout=%s — quiescing before reboot", job->rollout_id);
    return true;
}

// Apply the staged image. The default helper sets the boot partition and
// reboots; it does NOT return on success.
static void ota_on_install(const relay_ota_job_t* job, const esp_partition_t* partition) {
    ESP_LOGW(TAG, "OTA installing rollout=%s -> rebooting into '%s'",
             job->rollout_id, partition ? partition->label : "?");
    relay_ota_default_install(partition);
}

// Runs on the NEW image's first boot (partition state PENDING_VERIFY). Return
// true to commit (mark valid), false to roll back to the previous image. Do a
// REAL health check in production — sensors reading? network up? critical
// init OK? Returning true unconditionally defeats the rollback safety net.
static bool ota_on_post_install(const relay_ota_job_t* job) {
    ESP_LOGI(TAG, "OTA post-install health check: rollout=%s", job->rollout_id);
    bool healthy = true;   // <-- replace with a real check
    ESP_LOGI(TAG, "OTA post-install verdict: %s", healthy ? "COMMIT" : "ROLLBACK");
    return healthy;
}

// ============================================================================
// Main application
// ============================================================================

static void device_task(void* params) {
    // Heap-allocate: RelayDevice contains large static buffers.
    RelayDevice* device = new RelayDevice(k_device_config);

    device->connection.on_status([](relay_connection_status_t status) {
        switch (status) {
            case RELAY_STATUS_CONNECTED:    ESP_LOGI(TAG, "=== CONNECTED ===");    break;
            case RELAY_STATUS_DISCONNECTED: ESP_LOGW(TAG, "=== DISCONNECTED ==="); break;
            case RELAY_STATUS_RECONNECTING: ESP_LOGW(TAG, "=== RECONNECTING ==="); break;
            case RELAY_STATUS_RECONNECTED:  ESP_LOGI(TAG, "=== RECONNECTED ===");  break;
            default: break;
        }
    });

    // Register OTA hooks BEFORE connect: the boot sequence (post-install
    // verification of a freshly-flashed image) runs as soon as the SDK starts,
    // and needs on_post_install in place.
    device->ota.on_download(ota_on_download);
    device->ota.on_pre_install(ota_on_pre_install);
    device->ota.on_install(ota_on_install);
    device->ota.on_post_install(ota_on_post_install);

    relay_err_t err = device->connect();
    if (err != RELAY_OK) {
        ESP_LOGE(TAG, "Connect failed: %d", err);
        delete device;
        vTaskDelete(NULL);
        return;
    }

    // Optional: ask "anything for me right now?" instead of waiting for the
    // first poll tick. (Discovery also fires automatically on connect, on the
    // >=30 min timer, and on every push nudge.)
    device->ota.check();

    int counter = 0;
    while (true) {
        device->process();

        // Surface OTA progress (~every 2s) for visibility.
        if (counter % 200 == 0) {
            relay_ota_state_t st = device->ota.state();
            if (st.phase != RELAY_OTA_IDLE) {
                ESP_LOGI(TAG, "OTA state=%d rollout=%s %u/%u bytes",
                         (int)st.phase, st.rollout_id,
                         (unsigned)st.bytes_written, (unsigned)st.total_size);
            }
        }

        counter++;
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

// Seeed XIAO ESP32-C6: the WiFi RF path runs through an antenna switch that
// must be powered on (plus an antenna-select line). Skip this and WiFi usually
// fails to associate — the classic "C6 won't connect" trap. Pins/levels are
// per Seeed's XIAO ESP32-C6 wiki; VERIFY for your board revision. Remove this
// whole function + its call if you are not on a XIAO C6.
static void xiao_c6_enable_antenna(void) {
    gpio_reset_pin(GPIO_NUM_3);
    gpio_set_direction(GPIO_NUM_3, GPIO_MODE_OUTPUT);
    gpio_set_level(GPIO_NUM_3, 0);    // RF switch power: LOW = enabled
    gpio_reset_pin(GPIO_NUM_14);
    gpio_set_direction(GPIO_NUM_14, GPIO_MODE_OUTPUT);
    gpio_set_level(GPIO_NUM_14, 0);   // antenna select: LOW = onboard, HIGH = external u.FL
}

extern "C" void app_main(void) {
    ESP_LOGI(TAG, "Relay Device SDK — OTA example");

    // Print the running firmware version + which OTA slot booted. After an OTA
    // this version changes (and the partition flips ota_0 <-> ota_1) — the
    // clearest "did the update actually land?" signal.
    const esp_app_desc_t* desc = esp_app_get_description();
    const esp_partition_t* running = esp_ota_get_running_partition();
    ESP_LOGW(TAG, "==================================================");
    ESP_LOGW(TAG, "  FIRMWARE VERSION : %s", desc ? desc->version : "?");
    ESP_LOGW(TAG, "  RUNNING PARTITION: %s", running ? running->label : "?");
    ESP_LOGW(TAG, "==================================================");

    xiao_c6_enable_antenna();   // XIAO ESP32-C6 only — see note above

    // NVS is required: the SDK persists OTA's pending-install and
    // download-resume records here, and WiFi stores credentials.
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);

    wifi_init();

    xTaskCreate(device_task, "device_task", 16384, NULL, 5, NULL);
}
