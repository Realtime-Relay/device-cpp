#ifndef RELAY_OTA_H
#define RELAY_OTA_H

// ============================================================================
// OTAManager — desired-state OTA client for ESP32.
//
// Two discovery paths feed ONE download/install pipeline:
//   - PUSH (firmware_update): the engine sends a full job ONLY when this
//     rollout is the device's current FIFO head, so the device acts on the
//     payload immediately and always in order (fast path).
//   - POLL (job.poll): authoritative FIFO head, polled on connect, every
//     >=30 min, on manual check(), after every terminal status, and — the
//     last reversible checkpoint — immediately before install.
//
// The SDK owns download mechanics (presigned-URL fetch, streaming into the
// inactive A/B partition, SHA-256 verify, Range resume). The user owns install
// mechanics through four hooks. Reboot-spanning state lives in NVS.
//
// Spec: Specs/DeviceSDK/specCpp/ota.yaml
//
// NOTE: this is the largest manager and is mostly self-contained — its
// implementation lives in relay/internal/ota_engine.h (included at the bottom)
// rather than inline in device.h like the smaller managers.
// ============================================================================

#include <stdint.h>
#include <stddef.h>
#include <atomic>

#include <esp_log.h>
#include <esp_partition.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"

#include "relay/types.h"
#include "relay/errors.h"
#include "relay/internal/subject_builder.h"
#include "cJSON.h"

class RelayTransport;

// ─────────────────────────────────────────────────────────────
// Compile-time configuration
// ─────────────────────────────────────────────────────────────

// Discovery poll period (minutes). First poll fires on connect.
#ifndef RELAY_OTA_POLL_INTERVAL_MIN
#define RELAY_OTA_POLL_INTERVAL_MIN 45
#endif
// FLOOR = 30. Tighter polling hammers the engine at fleet scale for no gain —
// the push nudge already covers immediacy.
#if RELAY_OTA_POLL_INTERVAL_MIN < 30
#error "RELAY_OTA_POLL_INTERVAL_MIN must be >= 30 (the push nudge covers immediacy)"
#endif

// esp_http_client buffer_size_tx. Presigned S3 URLs are ~460 bytes; the IDF
// default 512 truncates the request line, so the floor is 1024.
#ifndef RELAY_OTA_HTTP_TX_BUFFER
#define RELAY_OTA_HTTP_TX_BUFFER 1024
#endif
#if RELAY_OTA_HTTP_TX_BUFFER < 1024
#error "RELAY_OTA_HTTP_TX_BUFFER must be >= 1024 (presigned URLs are ~460 bytes)"
#endif

// Download read/write granularity (bytes). Aligns with flash sector economics.
#ifndef RELAY_OTA_CHUNK_SIZE
#define RELAY_OTA_CHUNK_SIZE 4096
#endif

// Dedicated download task. Priority is low (yields to the user app). Stack
// must hold the mbedTLS handshake + record processing for the HTTPS GET; the
// transport's TLS-bearing tasks use 8192–16384, so 6144 (the original spec
// value) is unsafe under TLS — default raised to 8192. Bump on rich targets.
#ifndef RELAY_OTA_TASK_PRIORITY
#define RELAY_OTA_TASK_PRIORITY 3
#endif
#ifndef RELAY_OTA_TASK_STACK
#define RELAY_OTA_TASK_STACK 8192
#endif

// >0: reserve a dedicated mbedTLS arena (bytes) at boot for background
// downloads on no-PSRAM targets (recommended ~30720 on 512KB SRAM). 0: shared
// heap (fine with PSRAM, or when the app is quiesced in on_download).
#ifndef RELAY_OTA_TLS_ARENA_BYTES
#define RELAY_OTA_TLS_ARENA_BYTES 0
#endif

// expires_in (seconds) requested from the file-handler /url endpoint.
#ifndef RELAY_OTA_URL_TTL_S
#define RELAY_OTA_URL_TTL_S 3600
#endif

// Persist the download offset to NVS every N KB written (resume granularity).
#ifndef RELAY_OTA_RESUME_PERSIST_KB
#define RELAY_OTA_RESUME_PERSIST_KB 64
#endif

// NVS namespace for OTA's reboot-spanning records.
#ifndef RELAY_OTA_NVS_NAMESPACE
#define RELAY_OTA_NVS_NAMESPACE "relay_ota"
#endif

// HTTP token-exchange service name (matches the file-handler audience).
#ifndef RELAY_OTA_TOKEN_SERVICE
#define RELAY_OTA_TOKEN_SERVICE "file_handler"
#endif

// Field-buffer sizes for the job (fixed, static allocation — house style).
#define RELAY_OTA_ID_LEN       25   // Mongo ObjectId hex (24) + NUL
#define RELAY_OTA_NAME_LEN      64
#define RELAY_OTA_VERSION_LEN   32
#define RELAY_OTA_SHA256_LEN    65   // 64 hex + NUL
#define RELAY_OTA_EXT_LEN        9

// ─────────────────────────────────────────────────────────────
// Public types
// ─────────────────────────────────────────────────────────────

typedef enum {
    RELAY_OTA_DOWNLOAD_ONLY = 0,    // stage bytes, do not install
    RELAY_OTA_DOWNLOAD_INSTALL,     // download then install
    RELAY_OTA_INSTALL_ONLY          // install the already-staged image; do not download
} relay_ota_request_type_t;

// Phase reported in the OTAManager::state() snapshot (device-local view).
typedef enum {
    RELAY_OTA_IDLE = 0,
    RELAY_OTA_DOWNLOADING,
    RELAY_OTA_DOWNLOADED,
    RELAY_OTA_WAITING_WINDOW,       // staged, awaiting maintenance_window
    RELAY_OTA_INSTALLING
} relay_ota_state_phase_t;

// One OTA job — the unit both the push payload and the job.poll reply decode
// into. Fixed-size buffers; no heap for the scalars. user_config is a cJSON*
// owned by the SDK and valid ONLY for the duration of a hook call.
typedef struct {
    char  rollout_id[RELAY_OTA_ID_LEN];
    char  firmware_id[RELAY_OTA_ID_LEN];
    char  name[RELAY_OTA_NAME_LEN];
    char  version[RELAY_OTA_VERSION_LEN];
    char  sha256[RELAY_OTA_SHA256_LEN];     // lowercase hex
    char  ext[RELAY_OTA_EXT_LEN];
    size_t size;                            // firmware bytes (0 = unknown)
    relay_ota_request_type_t request_type;
    bool  force_download;                   // overrides on_download veto
    bool  force_install;                    // overrides on_pre_install veto
    const cJSON* user_config;               // SDK-owned; valid only during hook
} relay_ota_job_t;

// Snapshot for user-side progress display (OTAManager::state()).
typedef struct {
    relay_ota_state_phase_t phase;
    char     rollout_id[RELAY_OTA_ID_LEN];
    size_t   bytes_written;
    size_t   total_size;
} relay_ota_state_t;

// ─── User hooks (C function pointers — dispatch-table style) ───
//
// on_download : choose whether/where to download. Set *out_partition or leave
//               it NULL for esp_ota_get_next_update_partition(). Return false
//               to veto (overridden by job->force_download). Good place to
//               quiesce app worker tasks on no-PSRAM targets.
typedef bool (*relay_ota_download_cb_t)(const relay_ota_job_t* job,
                                        const esp_partition_t** out_partition);

// on_pre_install / on_post_install : a gate returning true=proceed/commit,
//               false=veto/rollback. pre_install veto is overridden by
//               job->force_install. post_install runs on the NEW image's first
//               boot (PENDING_VERIFY); true -> mark_app_valid, false -> revert.
typedef bool (*relay_ota_gate_cb_t)(const relay_ota_job_t* job);

// on_install : apply the staged image. Most users call
//              relay_ota_default_install(partition). A custom impl MUST
//              eventually reboot into the target (NVS pending record is
//              already written when this runs).
typedef void (*relay_ota_install_cb_t)(const relay_ota_job_t* job,
                                       const esp_partition_t* partition);

// Default install helper: esp_ota_set_boot_partition(partition) + esp_restart().
// Does not return on success.
relay_err_t relay_ota_default_install(const esp_partition_t* partition);

// ─────────────────────────────────────────────────────────────
// OTAManager
// ─────────────────────────────────────────────────────────────

class OTAManager {
public:
    explicit OTAManager(RelayTransport* transport) : transport_(transport) {}

    // ── Hook registration (call before connect, or anytime) ──
    relay_err_t on_download(relay_ota_download_cb_t cb) {
        if (!cb) return RELAY_ERR_VALIDATION;
        on_download_ = cb;
        return RELAY_OK;
    }
    relay_err_t on_pre_install(relay_ota_gate_cb_t cb) {
        if (!cb) return RELAY_ERR_VALIDATION;
        on_pre_install_ = cb;
        return RELAY_OK;
    }
    relay_err_t on_install(relay_ota_install_cb_t cb) {
        if (!cb) return RELAY_ERR_VALIDATION;
        on_install_ = cb;
        return RELAY_OK;
    }
    relay_err_t on_post_install(relay_ota_gate_cb_t cb) {
        if (!cb) return RELAY_ERR_VALIDATION;
        on_post_install_ = cb;
        return RELAY_OK;
    }

    // Manual discovery trigger — sets the reconcile flag; the poll happens on
    // the next process() iteration. Safe anytime (no-op while an OTA is
    // already in flight for the served job).
    relay_err_t check() {
        reconcile_due_.store(true, std::memory_order_relaxed);
        return RELAY_OK;
    }

    // Progress snapshot (not a callback). Copied under the state mutex.
    relay_ota_state_t state();

    // ── Internal API (driven by RelayDevice — not part of the user surface) ──

    // Run at connect, before user code resumes: subscribe to firmware_update,
    // resolve any NVS pending-install record (the boot sequence), fetch the
    // HTTP token, and arm the first poll. api_key is the device JWT (sent to
    // accounts.user.get_http_token). Idempotent for the subscription part.
    relay_err_t start(const char* api_key);

    // Re-subscribe firmware_update against the new NATS client (reconnect).
    void rebind_all();

    // Drive discovery: fire job.poll when the reconcile flag is set or the
    // >=30 min timer elapsed. Called from the transport's process loop.
    void tick();

private:
    // ── reconcile / pipeline (impl in relay/internal/ota_engine.h) ──
    void     subscribe_updates();
    void     poll_job();                       // request job.poll, feed reconcile()
    void     reconcile(const relay_ota_job_t* job);
    void     handle_install_only(const relay_ota_job_t* job); // INSTALL_ONLY: verify staged then install
    void     run_boot_sequence();              // pending-install record at boot
    void     push_status(const char* rollout_id, const char* phase, const char* error);
    void     fetch_token();                    // accounts.user.get_http_token (cached)
    void     on_poll_reply(const char* data, int len);   // job.poll reply -> reconcile
    void     on_token_reply(const char* data, int len);  // token reply -> cache
    bool     fetch_download_url(const char* firmware_id, char* out, size_t cap);
    bool     download_to_partition(const char* url, const esp_partition_t* part,
                                   const relay_ota_job_t* job, char* out_sha_hex);
    void     set_state(relay_ota_state_phase_t phase, const char* rollout_id,
                       size_t bytes_written, size_t total);
    static void download_task_entry(void* arg);
    void     download_task_loop();

    // Static anchor for the request/subscription trampolines (espidf-nats
    // sub_cb can't capture state). Trampolines are defined in the engine
    // (they need NATS::msg, which the public header avoids pulling in).
    static OTAManager* s_self_;

    RelayTransport* transport_;
    const char*     api_key_ = nullptr;        // device JWT (for get_http_token)

    // Registered hooks (all optional; defaults documented in the spec).
    relay_ota_download_cb_t on_download_     = nullptr;
    relay_ota_gate_cb_t     on_pre_install_  = nullptr;
    relay_ota_install_cb_t  on_install_      = nullptr;
    relay_ota_gate_cb_t     on_post_install_ = nullptr;

    // Discovery state.
    std::atomic<bool> reconcile_due_{false};
    unsigned long     last_poll_ms_ = 0;
    bool              started_      = false;

    // In-flight tracking: the rollout currently being downloaded/installed.
    // Empty string = idle. Guards reconcile re-entry (spec step 3).
    char              inflight_rollout_[RELAY_OTA_ID_LEN] = {0};

    // Last rollout the device fully resolved this session (installed, failed,
    // vetoed, or staged). reconcile skips it on poll so a dropped/late status
    // (engine still serving it) can't cause a re-report/re-attempt loop. A
    // fresh nudge (new activation or rollout.retry) clears it.
    char              handled_rollout_[RELAY_OTA_ID_LEN] = {0};

    // Progress snapshot + its guard.
    relay_ota_state_t state_     = {};
    SemaphoreHandle_t state_mtx_ = nullptr;

    // HTTP credentials from accounts.user.get_http_token (cached ~2h).
    char  token_[800]   = {0};       // HS256 bearer (JWT)
    char  http_url_[160] = {0};      // file-handler base URL
    std::atomic<bool> token_ready_{false};

    // The job handed to the download task (copied; user_config not retained).
    relay_ota_job_t   dl_job_  = {};

    // Download task.
    TaskHandle_t      dl_task_ = nullptr;
};

#endif // RELAY_OTA_H
