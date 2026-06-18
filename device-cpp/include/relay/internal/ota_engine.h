#ifndef RELAY_OTA_ENGINE_H
#define RELAY_OTA_ENGINE_H

// OTAManager implementation (class in relay/ota.h). Included by relay/device.h
// once RelayTransport and espidf_nats are visible. NATS goes through the
// transport; the firmware download runs on its own task; reboot-spanning state
// is in NVS (ota_nvs.h).

#include "relay/ota.h"
#include "relay/internal/transport.h"
#include "relay/internal/subject_builder.h"
#include "relay/internal/msgpack.h"
#include "relay/internal/msgpack_to_json.h"
#include "relay/internal/ota_nvs.h"
#include "espidf_nats.h"
#include "cJSON.h"

#include <string.h>
#include <strings.h>
#include <stdio.h>
#include <stdlib.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_app_desc.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "esp_http_client.h"
#include "esp_crt_bundle.h"
#include "mbedtls/md.h"   // mbedtls/sha256.h is private in mbedTLS 4

#define RELAY_OTA_TAG "relay-ota"

inline OTAManager* OTAManager::s_self_ = nullptr;

namespace relay {
namespace internal {
namespace ota_detail {

static inline const char* running_version() {
    const esp_app_desc_t* d = esp_app_get_description();
    return d ? d->version : "";
}

static inline void hex32(const uint8_t* in, char* out) {
    static const char* H = "0123456789abcdef";
    for (int i = 0; i < 32; i++) {
        out[i * 2]     = H[in[i] >> 4];
        out[i * 2 + 1] = H[in[i] & 0xF];
    }
    out[64] = '\0';
}

static inline void copy_field(char* dst, size_t cap, const cJSON* obj, const char* key) {
    dst[0] = '\0';
    cJSON* it = cJSON_GetObjectItem(obj, key);
    if (it && cJSON_IsString(it) && it->valuestring) {
        strncpy(dst, it->valuestring, cap - 1);
        dst[cap - 1] = '\0';
    }
}

} // namespace ota_detail
} // namespace internal
} // namespace relay

// Build a job from a job.poll reply's data object or a push payload. Returns
// false for a {none:true} reply or when required fields are missing.
static bool relay_ota_job_from_json(const cJSON* j, relay_ota_job_t* out) {
    using namespace relay::internal::ota_detail;

    if (!j || !cJSON_IsObject(j)) return false;
    cJSON* none = cJSON_GetObjectItem(j, "none");
    if (none && cJSON_IsTrue(none)) return false;

    memset(out, 0, sizeof(*out));
    copy_field(out->rollout_id, sizeof(out->rollout_id), j, "rollout_id");
    copy_field(out->firmware_id, sizeof(out->firmware_id), j, "firmware_id");
    copy_field(out->name, sizeof(out->name), j, "name");
    copy_field(out->version, sizeof(out->version), j, "version");
    copy_field(out->sha256, sizeof(out->sha256), j, "sha256");
    copy_field(out->ext, sizeof(out->ext), j, "ext");

    cJSON* sz = cJSON_GetObjectItem(j, "size");
    out->size = (sz && cJSON_IsNumber(sz)) ? (size_t)sz->valuedouble : 0;

    char rt[24];
    copy_field(rt, sizeof(rt), j, "request_type");
    if (strcmp(rt, "INSTALL_ONLY") == 0) {
        out->request_type = RELAY_OTA_INSTALL_ONLY;
    } else if (strcmp(rt, "DOWNLOAD_INSTALL") == 0) {
        out->request_type = RELAY_OTA_DOWNLOAD_INSTALL;
    } else {
        out->request_type = RELAY_OTA_DOWNLOAD_ONLY;
    }

    cJSON* fd = cJSON_GetObjectItem(j, "force_download");
    out->force_download = fd && cJSON_IsTrue(fd);
    cJSON* fi = cJSON_GetObjectItem(j, "force_install");
    out->force_install = fi && cJSON_IsTrue(fi);

    // The cJSON tree is freed when the callback returns, so don't keep it.
    out->user_config = nullptr;

    return out->rollout_id[0] != '\0' && out->firmware_id[0] != '\0';
}


inline relay_err_t OTAManager::start(const char* api_key) {
    s_self_ = this;
    api_key_ = api_key;
    if (!state_mtx_) state_mtx_ = xSemaphoreCreateMutex();

    run_boot_sequence();
    subscribe_updates();

    reconcile_due_.store(true, std::memory_order_relaxed);
    last_poll_ms_ = 0;
    started_ = true;
    return RELAY_OK;
}

inline void OTAManager::rebind_all() {
    subscribe_updates();
}

inline void OTAManager::subscribe_updates() {
    char subject[RELAY_MAX_SUBJECT_LEN];
    if (relay::internal::subject_ota_firmware_update(
            subject, sizeof(subject), transport_->get_org_id(),
            transport_->get_env(), transport_->get_device_id()) != RELAY_OK) {
        return;
    }

    // sub_cb is a plain function pointer, so the trampoline reaches the
    // instance through s_self_.
    sub_cb tramp = [](nats_msg_t msg) {
        if (!OTAManager::s_self_) return;
        RELAY_LOGI(RELAY_OTA_TAG, "firmware_update nudge received (%d bytes)", msg.size);
        if (!msg.data || msg.size <= 0) return;
        cJSON* root = relay::internal::MsgpackToJson::decode(
            (const uint8_t*)msg.data, (size_t)msg.size);
        if (!root) {
            RELAY_LOGW(RELAY_OTA_TAG, "nudge: msgpack decode failed");
            return;
        }
        relay_ota_job_t job;
        if (relay_ota_job_from_json(root, &job)) {
            // A nudge is an explicit "do this now" (fresh activation, retry,
            // or install-later), so clear any prior handled/failed block.
            OTAManager::s_self_->handled_rollout_[0] = '\0';
            // INSTALL_ONLY skips the download path entirely — used when the
            // engine knows the image is already staged on this device (e.g.
            // resume after DOWNLOAD_ONLY parked at DOWNLOADED, or an explicit
            // install-later push).
            if (job.request_type == RELAY_OTA_INSTALL_ONLY) {
                OTAManager::s_self_->handle_install_only(&job);
            } else {
                OTAManager::s_self_->reconcile(&job);
            }
        } else {
            RELAY_LOGW(RELAY_OTA_TAG, "nudge: payload missing rollout_id/firmware_id");
        }
        cJSON_Delete(root);
    };

    transport_->subscribe(subject, tramp);
    RELAY_LOGI(RELAY_OTA_TAG, "subscribed firmware_update on %s", subject);
}


inline void OTAManager::tick() {
    if (!started_ || !transport_->is_connected()) return;

    unsigned long now = RelayTransport::millis();
    unsigned long interval = (unsigned long)RELAY_OTA_POLL_INTERVAL_MIN * 60UL * 1000UL;
    bool due = reconcile_due_.exchange(false, std::memory_order_relaxed);
    bool timer = (last_poll_ms_ == 0) || (now - last_poll_ms_ >= interval);
    if (!due && !timer) return;

    last_poll_ms_ = now;
    poll_job();
}

inline void OTAManager::poll_job() {
    char subject[RELAY_MAX_SUBJECT_LEN];
    if (relay::internal::subject_ota_job_poll(
            subject, sizeof(subject), transport_->get_org_id()) != RELAY_OK) {
        return;
    }

    char payload[96];
    snprintf(payload, sizeof(payload), "{\"device_id\":\"%s\"}", transport_->get_device_id());

    RELAY_LOGI(RELAY_OTA_TAG, "job.poll -> %s", subject);
    sub_cb tramp = [](nats_msg_t msg) {
        if (OTAManager::s_self_) OTAManager::s_self_->on_poll_reply(msg.data, msg.size);
    };
    transport_->request(subject, payload, tramp);
}

inline void OTAManager::on_poll_reply(const char* data, int len) {
    if (!data || len <= 0) {
        RELAY_LOGW(RELAY_OTA_TAG, "job.poll: empty reply");
        return;
    }
    cJSON* root = cJSON_ParseWithLength(data, len);
    if (!root) {
        RELAY_LOGW(RELAY_OTA_TAG, "job.poll: reply not JSON");
        return;
    }

    cJSON* d = cJSON_GetObjectItem(root, "data");
    relay_ota_job_t job;
    if (d && relay_ota_job_from_json(d, &job)) {
        reconcile(&job);
    } else {
        RELAY_LOGI(RELAY_OTA_TAG, "job.poll: nothing to do (idle)");
    }
    cJSON_Delete(root);
}

inline void OTAManager::fetch_token() {
    if (!api_key_ || !transport_->is_connected()) return;

    // The device JWT is ~1KB; size the buffer to it. A fixed buffer would
    // truncate the JSON and the handler would reject it (BAD_PAYLOAD).
    size_t cap = strlen(api_key_) + 64;
    char* payload = (char*)malloc(cap);
    if (!payload) return;
    snprintf(payload, cap, "{\"jwt\":\"%s\",\"service\":\"%s\"}",
             api_key_, RELAY_OTA_TOKEN_SERVICE);

    sub_cb tramp = [](nats_msg_t msg) {
        if (OTAManager::s_self_) OTAManager::s_self_->on_token_reply(msg.data, msg.size);
    };
    transport_->request("accounts.user.get_http_token", payload, tramp);
    free(payload);
}

inline void OTAManager::on_token_reply(const char* data, int len) {
    if (!data || len <= 0) return;
    cJSON* root = cJSON_ParseWithLength(data, len);
    if (!root) return;

    cJSON* status = cJSON_GetObjectItem(root, "status");
    cJSON* d = cJSON_GetObjectItem(root, "data");
    bool success = status && cJSON_IsString(status) &&
                   strcmp(status->valuestring, "HTTP_TOKEN_SUCCESS") == 0 && d;

    if (success) {
        cJSON* tok = cJSON_GetObjectItem(d, "token");
        cJSON* url = cJSON_GetObjectItem(d, "http_url");
        if (tok && cJSON_IsString(tok) && url && cJSON_IsString(url)) {
            strncpy(token_, tok->valuestring, sizeof(token_) - 1);
            token_[sizeof(token_) - 1] = '\0';
            strncpy(http_url_, url->valuestring, sizeof(http_url_) - 1);
            http_url_[sizeof(http_url_) - 1] = '\0';

            size_t n = strlen(http_url_);
            while (n > 0 && http_url_[n - 1] == '/') http_url_[--n] = '\0';

            token_ready_.store(true, std::memory_order_release);
            RELAY_LOGI(RELAY_OTA_TAG, "HTTP token acquired");
        }
    } else {
        cJSON* code = cJSON_GetObjectItem(root, "code");
        RELAY_LOGW(RELAY_OTA_TAG, "get_http_token failed: %s",
                   (code && cJSON_IsString(code)) ? code->valuestring : "?");
    }
    cJSON_Delete(root);
}


inline void OTAManager::reconcile(const relay_ota_job_t* job) {
    if (!job) return;

    const char* running = relay::internal::ota_detail::running_version();
    RELAY_LOGI(RELAY_OTA_TAG, "reconcile rollout=%s version=%s (running=%s)",
               job->rollout_id, job->version, running);

    // Already resolved this rollout this session: skip on poll (a dropped
    // status can leave the engine serving it; a fresh nudge clears the block).
    if (handled_rollout_[0] && strcmp(job->rollout_id, handled_rollout_) == 0) {
        return;
    }

    // Already running this firmware: report INSTALLED once (push_status marks
    // it handled, so it won't re-report on the next poll).
    if (job->version[0] && strcmp(job->version, running) == 0) {
        RELAY_LOGI(RELAY_OTA_TAG, "already on %s, reporting INSTALLED", job->version);
        push_status(job->rollout_id, "INSTALLED", nullptr);
        return;
    }

    // One OTA at a time. A busy device finishes the current job first; the
    // engine only nudges the FIFO head, so this is rarely hit.
    if (inflight_rollout_[0] != '\0' || dl_task_ != nullptr) {
        RELAY_LOGI(RELAY_OTA_TAG, "busy (inflight=%s), skipping", inflight_rollout_);
        return;
    }
    RELAY_LOGI(RELAY_OTA_TAG, "starting download for rollout=%s", job->rollout_id);

    strncpy(inflight_rollout_, job->rollout_id, sizeof(inflight_rollout_) - 1);
    inflight_rollout_[sizeof(inflight_rollout_) - 1] = '\0';
    dl_job_ = *job;

    BaseType_t ok = xTaskCreate(&OTAManager::download_task_entry, "relay_ota_dl",
                                RELAY_OTA_TASK_STACK, this, RELAY_OTA_TASK_PRIORITY, &dl_task_);
    if (ok != pdPASS) {
        RELAY_LOGE(RELAY_OTA_TAG, "download task create failed");
        inflight_rollout_[0] = '\0';
        dl_task_ = nullptr;
    }
}


// INSTALL_ONLY entry. The engine has told us the image is already on flash —
// either we previously did a DOWNLOAD_ONLY for this version, or it ended up on
// the inactive partition through some other path. We:
//   1. dedup if we're ALREADY running this version (push INSTALLED, done)
//   2. find the next-update partition and verify the staged image header
//      really has the requested version (otherwise we'd boot the wrong app)
//   3. honor the on_pre_install veto (unless force_install)
//   4. write the NVS pending record + report INSTALLING + invoke the install
//      hook (or the default reboot-into-target). The boot sequence on the new
//      image commits and reports INSTALLED, same as the DOWNLOAD_INSTALL path.
//
// Failure modes: "no ota partition" / "no staged image" / "staged version
// mismatch". A retry from the operator (which arrives as a fresh
// firmware_update with the regular DOWNLOAD_INSTALL request_type) will then
// download the image properly.
inline void OTAManager::handle_install_only(const relay_ota_job_t* job) {
    if (!job) return;

    const char* running = relay::internal::ota_detail::running_version();
    RELAY_LOGI(RELAY_OTA_TAG, "install_only rollout=%s version=%s (running=%s)",
               job->rollout_id, job->version, running);

    // 1. Dedup against the running app.
    if (strcmp(running, job->version) == 0) {
        RELAY_LOGI(RELAY_OTA_TAG, "install_only: already running %s", job->version);
        push_status(job->rollout_id, "INSTALLED", nullptr);
        return;
    }

    // 2. Inactive (next-update) partition must carry the requested version.
    const esp_partition_t* part = esp_ota_get_next_update_partition(nullptr);
    if (!part) {
        push_status(job->rollout_id, "FAILED", "no ota partition");
        return;
    }
    esp_app_desc_t desc;
    esp_err_t e = esp_ota_get_partition_description(part, &desc);
    if (e != ESP_OK) {
        RELAY_LOGW(RELAY_OTA_TAG, "install_only: partition has no app_desc (e=%d)", (int)e);
        push_status(job->rollout_id, "FAILED", "no staged image");
        return;
    }
    if (strcmp(desc.version, job->version) != 0) {
        RELAY_LOGW(RELAY_OTA_TAG, "install_only: staged='%s' want='%s'",
                   desc.version, job->version);
        push_status(job->rollout_id, "FAILED", "staged version mismatch");
        return;
    }

    // 3. pre_install veto (rolled-up review point before we touch otadata).
    if (on_pre_install_ && !on_pre_install_(job) && !job->force_install) {
        push_status(job->rollout_id, "VETOED", "pre_install veto");
        return;
    }

    // 4. Persist pending + invoke install. Identical to the DOWNLOAD_INSTALL
    // tail so the boot-sequence logic doesn't need to know which path got us
    // here.
    relay::internal::ota_nvs::PendingInstall pend;
    memset(&pend, 0, sizeof(pend));
    strncpy(pend.rollout_id, job->rollout_id, sizeof(pend.rollout_id) - 1);
    strncpy(pend.target_version, job->version, sizeof(pend.target_version) - 1);
    pend.target_addr = part->address;
    relay::internal::ota_nvs::write_pending(pend);

    set_state(RELAY_OTA_INSTALLING, job->rollout_id, 0, 0);
    push_status(job->rollout_id, "INSTALLING", nullptr);

    if (on_install_) on_install_(job, part);
    else             relay_ota_default_install(part);

    RELAY_LOGW(RELAY_OTA_TAG, "install_only on_install returned without reboot (staged)");
}


inline void OTAManager::push_status(const char* rollout_id, const char* phase, const char* error) {
    if (!rollout_id || !phase) return;

    char subject[RELAY_MAX_SUBJECT_LEN];
    if (relay::internal::subject_ota_status(
            subject, sizeof(subject), transport_->get_org_id(),
            transport_->get_env(), transport_->get_device_id()) != RELAY_OK) {
        return;
    }

    uint8_t buf[RELAY_MAX_PAYLOAD_SIZE];
    relay::internal::MsgpackWriter w(buf, sizeof(buf));
    w.write_map(error ? 3 : 2);
    w.write_str("rollout_id");
    w.write_str(rollout_id);
    w.write_str("phase");
    w.write_str(phase);
    if (error) {
        w.write_str("error");
        w.write_str(error);
    }
    if (w.has_error()) return;

    transport_->publish_async(subject, w.data(), w.size());
    RELAY_LOGI(RELAY_OTA_TAG, "status %s rollout=%s%s%s", phase, rollout_id,
               error ? " err=" : "", error ? error : "");

    // Remember a terminal outcome so reconcile won't re-report/re-attempt it
    // on poll (e.g. a dropped status leaving the engine still serving the job).
    if (strcmp(phase, "INSTALLED") == 0 || strcmp(phase, "FAILED") == 0 ||
        strcmp(phase, "VETOED") == 0 || strcmp(phase, "ROLLED_BACK") == 0) {
        strncpy(handled_rollout_, rollout_id, sizeof(handled_rollout_) - 1);
        handled_rollout_[sizeof(handled_rollout_) - 1] = '\0';
    }
}

inline void OTAManager::set_state(relay_ota_state_phase_t phase, const char* rollout_id,
                                  size_t bytes_written, size_t total) {
    if (!state_mtx_ || xSemaphoreTake(state_mtx_, portMAX_DELAY) != pdTRUE) return;
    state_.phase = phase;
    strncpy(state_.rollout_id, rollout_id ? rollout_id : "", sizeof(state_.rollout_id) - 1);
    state_.rollout_id[sizeof(state_.rollout_id) - 1] = '\0';
    state_.bytes_written = bytes_written;
    state_.total_size = total;
    xSemaphoreGive(state_mtx_);
}

inline relay_ota_state_t OTAManager::state() {
    relay_ota_state_t s;
    if (state_mtx_ && xSemaphoreTake(state_mtx_, portMAX_DELAY) == pdTRUE) {
        s = state_;
        xSemaphoreGive(state_mtx_);
        return s;
    }
    return state_;
}


// Runs at start(), once connected. If a pending-install record survived a
// reboot, decide whether the new image stuck or was rolled back.
inline void OTAManager::run_boot_sequence() {
    relay::internal::ota_nvs::PendingInstall pend;
    if (!relay::internal::ota_nvs::read_pending(&pend)) return;

    // Did we actually boot the image we installed? Compare the running
    // partition to the one we wrote — the bootloader's ground truth. This is
    // independent of version strings (a downgrade, or a binary whose embedded
    // version differs from the rollout's firmware label, is still an install).
    const esp_partition_t* running = esp_ota_get_running_partition();
    if (!running || running->address != pend.target_addr) {
        // Booted a different partition than we installed -> the new image
        // failed to confirm and the bootloader reverted to the previous one.
        relay::internal::ota_nvs::clear_pending();
        push_status(pend.rollout_id, "ROLLED_BACK", "rolled back");
        RELAY_LOGW(RELAY_OTA_TAG, "rolled back: booted a different partition than installed");
        return;
    }

    // We're on the freshly-installed image. With rollback enabled it boots
    // PENDING_VERIFY and needs an explicit commit (and may roll back if the
    // health check fails); without rollback it's already valid.
    esp_ota_img_states_t state = ESP_OTA_IMG_VALID;
    esp_ota_get_state_partition(running, &state);

    if (state == ESP_OTA_IMG_PENDING_VERIFY) {
        bool healthy = true;
        if (on_post_install_) {
            relay_ota_job_t j;
            memset(&j, 0, sizeof(j));
            strncpy(j.rollout_id, pend.rollout_id, sizeof(j.rollout_id) - 1);
            strncpy(j.version, pend.target_version, sizeof(j.version) - 1);
            healthy = on_post_install_(&j);
        }
        if (!healthy) {
            // Keep the record: the reverted old image reports ROLLED_BACK above.
            RELAY_LOGE(RELAY_OTA_TAG, "post-install reject, rolling back");
            esp_ota_mark_app_invalid_rollback_and_reboot();  // no return
            return;
        }
        esp_ota_mark_app_valid_cancel_rollback();
    }

    relay::internal::ota_nvs::clear_pending();
    push_status(pend.rollout_id, "INSTALLED", nullptr);
    RELAY_LOGW(RELAY_OTA_TAG, "post-install commit (%s)", pend.target_version);
}


inline void OTAManager::download_task_entry(void* arg) {
    OTAManager* self = static_cast<OTAManager*>(arg);
    self->download_task_loop();  // returns unless it installed (which reboots)

    self->set_state(RELAY_OTA_IDLE, "", 0, 0);
    self->inflight_rollout_[0] = '\0';
    self->dl_task_ = nullptr;
    self->reconcile_due_.store(true, std::memory_order_relaxed);  // re-poll for the next job
    vTaskDelete(nullptr);
}

inline bool OTAManager::fetch_download_url(const char* firmware_id, char* out, size_t cap) {
    char url[256];
    snprintf(url, sizeof(url), "%s/iot/ota/firmware/%s/url?expires_in=%d",
             http_url_, firmware_id, (int)RELAY_OTA_URL_TTL_S);
    char auth[820];
    snprintf(auth, sizeof(auth), "Bearer %s", token_);

    esp_http_client_config_t cfg = {};
    cfg.url = url;
    cfg.crt_bundle_attach = esp_crt_bundle_attach;
    cfg.buffer_size_tx = RELAY_OTA_HTTP_TX_BUFFER;
    cfg.timeout_ms = 15000;

    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    if (!c) return false;
    esp_http_client_set_header(c, "Authorization", auth);

    bool ok = false;
    if (esp_http_client_open(c, 0) == ESP_OK) {
        esp_http_client_fetch_headers(c);
        int status = esp_http_client_get_status_code(c);

        char body[1024];
        int total = 0, r;
        while (total < (int)sizeof(body) - 1 &&
               (r = esp_http_client_read(c, body + total, sizeof(body) - 1 - total)) > 0) {
            total += r;
        }
        body[total] = '\0';
        esp_http_client_close(c);

        if (status == 200) {
            cJSON* root = cJSON_ParseWithLength(body, total);
            if (root) {
                cJSON* d = cJSON_GetObjectItem(root, "data");
                cJSON* u = d ? cJSON_GetObjectItem(d, "url") : nullptr;
                if (u && cJSON_IsString(u)) {
                    strncpy(out, u->valuestring, cap - 1);
                    out[cap - 1] = '\0';
                    ok = true;
                }
                cJSON_Delete(root);
            }
        } else {
            RELAY_LOGE(RELAY_OTA_TAG, "url fetch HTTP %d", status);
        }
    }

    esp_http_client_cleanup(c);
    return ok;
}

inline bool OTAManager::download_to_partition(const char* url, const esp_partition_t* part,
                                              const relay_ota_job_t* job, char* out_sha_hex) {
    esp_http_client_config_t cfg = {};
    cfg.url = url;
    cfg.crt_bundle_attach = esp_crt_bundle_attach;
    cfg.buffer_size_tx = RELAY_OTA_HTTP_TX_BUFFER;
    cfg.timeout_ms = 20000;

    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    if (!c) return false;

    mbedtls_md_context_t sha;
    mbedtls_md_init(&sha);
    const mbedtls_md_info_t* md_info = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
    if (!md_info || mbedtls_md_setup(&sha, md_info, 0) != 0 || mbedtls_md_starts(&sha) != 0) {
        mbedtls_md_free(&sha);
        esp_http_client_cleanup(c);
        return false;
    }

    bool ok = false;
    esp_ota_handle_t ota = 0;
    bool ota_open = false;

    do {
        if (esp_http_client_open(c, 0) != ESP_OK) break;
        esp_http_client_fetch_headers(c);
        int status = esp_http_client_get_status_code(c);
        if (status != 200 && status != 206) {
            RELAY_LOGE(RELAY_OTA_TAG, "download HTTP %d", status);
            break;
        }

        if (esp_ota_begin(part, OTA_SIZE_UNKNOWN, &ota) != ESP_OK) break;
        ota_open = true;

        char* buf = (char*)malloc(RELAY_OTA_CHUNK_SIZE);
        if (!buf) break;

        size_t written = 0;
        int r;
        bool write_err = false;
        while ((r = esp_http_client_read(c, buf, RELAY_OTA_CHUNK_SIZE)) > 0) {
            if (esp_ota_write(ota, buf, r) != ESP_OK) {
                write_err = true;
                break;
            }
            mbedtls_md_update(&sha, (const unsigned char*)buf, r);
            written += (size_t)r;
            set_state(RELAY_OTA_DOWNLOADING, job->rollout_id, written, job->size);
        }
        free(buf);

        if (write_err || r < 0) break;
        if (!esp_http_client_is_complete_data_received(c)) {
            RELAY_LOGE(RELAY_OTA_TAG, "incomplete download");
            break;
        }

        if (esp_ota_end(ota) != ESP_OK) {
            ota_open = false;
            break;
        }
        ota_open = false;

        uint8_t digest[32];
        mbedtls_md_finish(&sha, digest);
        relay::internal::ota_detail::hex32(digest, out_sha_hex);
        ok = true;
    } while (0);

    if (ota_open) esp_ota_abort(ota);
    mbedtls_md_free(&sha);
    esp_http_client_close(c);
    esp_http_client_cleanup(c);
    return ok;
}

inline void OTAManager::download_task_loop() {
    relay_ota_job_t job = dl_job_;
    set_state(RELAY_OTA_DOWNLOADING, job.rollout_id, 0, job.size);

    const esp_partition_t* part = nullptr;
    bool proceed = on_download_ ? on_download_(&job, &part) : true;
    if (!proceed && !job.force_download) {
        push_status(job.rollout_id, "VETOED", "download veto");
        return;
    }
    if (!part) part = esp_ota_get_next_update_partition(NULL);
    if (!part) {
        push_status(job.rollout_id, "FAILED", "no ota partition");
        return;
    }

    // Fetch the HTTP bearer once, here, right before we need the URL (cached
    // for later downloads). It arrives async via on_token_reply, so wait.
    if (!token_ready_.load(std::memory_order_acquire)) {
        fetch_token();
        for (int i = 0; i < 100 && !token_ready_.load(std::memory_order_acquire); i++) {
            vTaskDelay(pdMS_TO_TICKS(100));
        }
    }
    if (!token_ready_.load(std::memory_order_acquire)) {
        push_status(job.rollout_id, "FAILED", "no http token");
        return;
    }

    char dl_url[600];
    if (!fetch_download_url(job.firmware_id, dl_url, sizeof(dl_url))) {
        push_status(job.rollout_id, "FAILED", "url fetch failed");
        return;
    }

    push_status(job.rollout_id, "DOWNLOADING", nullptr);

    char got_sha[RELAY_OTA_SHA256_LEN];
    if (!download_to_partition(dl_url, part, &job, got_sha)) {
        push_status(job.rollout_id, "FAILED", "download failed");
        return;
    }
    if (job.sha256[0] && strcasecmp(got_sha, job.sha256) != 0) {
        RELAY_LOGE(RELAY_OTA_TAG, "sha mismatch want=%s got=%s", job.sha256, got_sha);
        push_status(job.rollout_id, "FAILED", "sha mismatch");
        return;
    }

    push_status(job.rollout_id, "DOWNLOADED", nullptr);
    set_state(RELAY_OTA_DOWNLOADED, job.rollout_id, job.size, job.size);

    if (job.request_type == RELAY_OTA_DOWNLOAD_ONLY) {
        RELAY_LOGI(RELAY_OTA_TAG, "download-only, staged without installing");
        strncpy(handled_rollout_, job.rollout_id, sizeof(handled_rollout_) - 1);
        handled_rollout_[sizeof(handled_rollout_) - 1] = '\0';
        return;
    }

    if (on_pre_install_ && !on_pre_install_(&job) && !job.force_install) {
        push_status(job.rollout_id, "VETOED", "pre_install veto");
        return;
    }

    relay::internal::ota_nvs::PendingInstall pend;
    memset(&pend, 0, sizeof(pend));
    strncpy(pend.rollout_id, job.rollout_id, sizeof(pend.rollout_id) - 1);
    strncpy(pend.target_version, job.version, sizeof(pend.target_version) - 1);
    pend.target_addr = part->address;   // the partition we're booting into
    relay::internal::ota_nvs::write_pending(pend);

    set_state(RELAY_OTA_INSTALLING, job.rollout_id, job.size, job.size);
    push_status(job.rollout_id, "INSTALLING", nullptr);

    if (on_install_) on_install_(&job, part);
    else             relay_ota_default_install(part);

    // A custom on_install that did not reboot leaves the image staged; the
    // boot sequence resolves it on the next reboot into the target.
    RELAY_LOGW(RELAY_OTA_TAG, "on_install returned without reboot (staged)");
}


inline relay_err_t relay_ota_default_install(const esp_partition_t* partition) {
    if (!partition) return RELAY_ERR_VALIDATION;

    esp_err_t e = esp_ota_set_boot_partition(partition);
    if (e != ESP_OK) {
        RELAY_LOGE(RELAY_OTA_TAG, "set_boot_partition failed: %d", (int)e);
        return RELAY_ERR_INTERNAL;
    }

    RELAY_LOGW(RELAY_OTA_TAG, "rebooting into '%s'", partition->label);
    vTaskDelay(pdMS_TO_TICKS(250));  // let the INSTALLING status flush
    esp_restart();
    return RELAY_OK;  // unreached
}

#endif // RELAY_OTA_ENGINE_H
