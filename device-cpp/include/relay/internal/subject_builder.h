#ifndef RELAY_SUBJECT_BUILDER_H
#define RELAY_SUBJECT_BUILDER_H

#include <string.h>
#include <stdio.h>
#include "relay/types.h"

namespace relay {
namespace internal {

// Validate user-supplied token: ^[A-Za-z0-9_-]+$
static inline bool validate_token(const char* token) {
    if (token == NULL || token[0] == '\0') return false;
    for (const char* p = token; *p; p++) {
        char c = *p;
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
              (c >= '0' && c <= '9') || c == '_' || c == '-'))
            return false;
    }
    return true;
}

static inline relay_err_t subject_rpc(char* out, size_t cap,
    const char* org_id, const char* env, const char* device_id, const char* name) {
    if (!validate_token(name)) return RELAY_ERR_VALIDATION;
    int n = snprintf(out, cap, "%s.%s.command.rpc.%s.%s", org_id, env, device_id, name);
    return (n > 0 && (size_t)n < cap) ? RELAY_OK : RELAY_ERR_VALIDATION;
}

static inline relay_err_t subject_command(char* out, size_t cap,
    const char* org_id, const char* env, const char* device_id, const char* name) {
    if (!validate_token(name)) return RELAY_ERR_VALIDATION;
    int n = snprintf(out, cap, "%s.%s.command.queue.%s.%s", org_id, env, device_id, name);
    return (n > 0 && (size_t)n < cap) ? RELAY_OK : RELAY_ERR_VALIDATION;
}

static inline relay_err_t subject_telemetry(char* out, size_t cap,
    const char* org_id, const char* env, const char* device_id, const char* metric) {
    if (!validate_token(metric)) return RELAY_ERR_VALIDATION;
    int n = snprintf(out, cap, "%s.%s.telemetry.%s.%s", org_id, env, device_id, metric);
    return (n > 0 && (size_t)n < cap) ? RELAY_OK : RELAY_ERR_VALIDATION;
}

static inline relay_err_t subject_event(char* out, size_t cap,
    const char* org_id, const char* env, const char* device_id, const char* event_name) {
    if (!validate_token(event_name)) return RELAY_ERR_VALIDATION;
    int n = snprintf(out, cap, "%s.%s.events.%s.%s", org_id, env, device_id, event_name);
    return (n > 0 && (size_t)n < cap) ? RELAY_OK : RELAY_ERR_VALIDATION;
}

static inline relay_err_t subject_log(char* out, size_t cap,
    const char* org_id, const char* env, const char* device_id, const char* type) {
    if (!type) return RELAY_ERR_VALIDATION;
    if (strcmp(type, "info") != 0 &&
        strcmp(type, "warn") != 0 &&
        strcmp(type, "error") != 0) {
        return RELAY_ERR_VALIDATION;
    }
    int n = snprintf(out, cap, "%s.%s.logs.%s.%s", org_id, env, device_id, type);
    return (n > 0 && (size_t)n < cap) ? RELAY_OK : RELAY_ERR_VALIDATION;
}

static inline relay_err_t subject_config_get(char* out, size_t cap, const char* org_id) {
    int n = snprintf(out, cap, "api.iot.devices.%s.sdk.config.get", org_id);
    return (n > 0 && (size_t)n < cap) ? RELAY_OK : RELAY_ERR_VALIDATION;
}

static inline relay_err_t subject_config_set(char* out, size_t cap, const char* org_id) {
    int n = snprintf(out, cap, "api.iot.devices.%s.sdk.config.update", org_id);
    return (n > 0 && (size_t)n < cap) ? RELAY_OK : RELAY_ERR_VALIDATION;
}

static inline relay_err_t subject_schema_get(char* out, size_t cap, const char* org_id) {
    int n = snprintf(out, cap, "api.iot.devices.%s.sdk.schema.get", org_id);
    return (n > 0 && (size_t)n < cap) ? RELAY_OK : RELAY_ERR_VALIDATION;
}

// ─── OTA subjects ───────────────────────────────────────────
// Device-facing OTA subjects are PREFIX-LESS ({org}.{env}.ota.{device}.{action});
// the ota-engine speaks export.*/route.* on the service-account side and the
// NATS account import/export config maps them. The device's API key grants
// publish+subscribe on {org}.*.ota.*.* and publish on api.iot.ota.{org}.>.

// Device -> engine status push: {org}.{env}.ota.{device}.status
static inline relay_err_t subject_ota_status(char* out, size_t cap,
    const char* org_id, const char* env, const char* device_id) {
    int n = snprintf(out, cap, "%s.%s.ota.%s.status", org_id, env, device_id);
    return (n > 0 && (size_t)n < cap) ? RELAY_OK : RELAY_ERR_VALIDATION;
}

// Engine -> device immediate-action nudge: import.{org}.{env}.ota.{device}.firmware_update
// Payload carries job.request_type (DOWNLOAD_ONLY | DOWNLOAD_INSTALL | INSTALL_ONLY) so
// the same subject handles fresh deploys, staged-only downloads, and install-later pushes.
static inline relay_err_t subject_ota_firmware_update(char* out, size_t cap,
    const char* org_id, const char* env, const char* device_id) {
    int n = snprintf(out, cap, "import.%s.%s.ota.%s.firmware_update", org_id, env, device_id);
    return (n > 0 && (size_t)n < cap) ? RELAY_OK : RELAY_ERR_VALIDATION;
}

// Device -> engine FIFO poll (Svcm endpoint, request/reply): api.iot.ota.{org}.job.poll
static inline relay_err_t subject_ota_job_poll(char* out, size_t cap, const char* org_id) {
    int n = snprintf(out, cap, "api.iot.ota.%s.job.poll", org_id);
    return (n > 0 && (size_t)n < cap) ? RELAY_OK : RELAY_ERR_VALIDATION;
}

} // namespace internal
} // namespace relay

#endif // RELAY_SUBJECT_BUILDER_H
