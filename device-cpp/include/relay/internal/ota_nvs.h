#ifndef RELAY_OTA_NVS_H
#define RELAY_OTA_NVS_H

// Reboot-spanning OTA state in NVS. v1 keeps only the pending-install record
// (download-resume offset persistence is a later addition). Namespace +
// field sizes come from relay/ota.h.

#include <string.h>
#include <stdint.h>
#include "nvs.h"
#include "esp_err.h"
#include "relay/ota.h"

namespace relay {
namespace internal {
namespace ota_nvs {

// Written just before on_install; cleared when the new image's first boot is
// reported (INSTALLED) or a rollback is reported by the reverted old image.
struct PendingInstall {
    char     rollout_id[RELAY_OTA_ID_LEN];
    char     target_version[RELAY_OTA_VERSION_LEN];
    uint32_t target_addr;   // flash offset of the partition we installed into
};

static const char* KEY_PEND = "pend";

static inline bool write_pending(const PendingInstall& rec) {
    nvs_handle_t h;
    if (nvs_open(RELAY_OTA_NVS_NAMESPACE, NVS_READWRITE, &h) != ESP_OK) return false;
    esp_err_t e = nvs_set_blob(h, KEY_PEND, &rec, sizeof(rec));
    if (e == ESP_OK) e = nvs_commit(h);
    nvs_close(h);
    return e == ESP_OK;
}

// Returns true and fills *rec if a pending record exists; false otherwise.
static inline bool read_pending(PendingInstall* rec) {
    nvs_handle_t h;
    if (nvs_open(RELAY_OTA_NVS_NAMESPACE, NVS_READONLY, &h) != ESP_OK) return false;
    size_t len = sizeof(*rec);
    esp_err_t e = nvs_get_blob(h, KEY_PEND, rec, &len);
    nvs_close(h);
    return e == ESP_OK && len == sizeof(*rec);
}

static inline void clear_pending() {
    nvs_handle_t h;
    if (nvs_open(RELAY_OTA_NVS_NAMESPACE, NVS_READWRITE, &h) != ESP_OK) return;
    nvs_erase_key(h, KEY_PEND);   // ESP_ERR_NVS_NOT_FOUND is fine
    nvs_commit(h);
    nvs_close(h);
}

} // namespace ota_nvs
} // namespace internal
} // namespace relay

#endif // RELAY_OTA_NVS_H
