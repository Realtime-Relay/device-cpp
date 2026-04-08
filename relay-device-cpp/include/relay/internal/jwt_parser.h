#ifndef RELAY_JWT_PARSER_H
#define RELAY_JWT_PARSER_H

#include <string.h>
#include <stdint.h>
#include <mbedtls/base64.h>
#include "relay/types.h"

namespace relay {
namespace internal {

// Extract a string field from JSON: "key":"value"
// Writes value to out (null-terminated), returns true on success.
static inline bool json_extract_string(const char* json, const char* key,
                                        char* out, size_t out_cap) {
    char search[64];
    snprintf(search, sizeof(search), "\"%s\":\"", key);
    const char* start = strstr(json, search);
    if (!start) return false;
    start += strlen(search);
    const char* end = strchr(start, '"');
    if (!end) return false;
    size_t len = end - start;
    if (len >= out_cap) return false;
    memcpy(out, start, len);
    out[len] = '\0';
    return true;
}

// Parse JWT payload (middle segment) and extract org_id, device_id, env.
// JWT format: header.payload.signature (each base64url encoded)
static inline relay_err_t parse_jwt(const char* jwt,
                                     char* org_id, size_t org_id_cap,
                                     char* device_id, size_t device_id_cap,
                                     char* env, size_t env_cap) {
    if (!jwt) return RELAY_ERR_INVALID_CONFIG;

    // Find payload segment (between first and second '.')
    const char* dot1 = strchr(jwt, '.');
    if (!dot1) return RELAY_ERR_INVALID_CONFIG;
    const char* payload_start = dot1 + 1;
    const char* dot2 = strchr(payload_start, '.');
    if (!dot2) return RELAY_ERR_INVALID_CONFIG;

    size_t b64_len = dot2 - payload_start;

    // Base64url to base64: replace - with +, _ with /
    char b64[2048];
    if (b64_len >= sizeof(b64)) return RELAY_ERR_INVALID_CONFIG;
    memcpy(b64, payload_start, b64_len);
    b64[b64_len] = '\0';

    for (size_t i = 0; i < b64_len; i++) {
        if (b64[i] == '-') b64[i] = '+';
        else if (b64[i] == '_') b64[i] = '/';
    }

    // Add padding
    while (b64_len % 4 != 0) {
        b64[b64_len++] = '=';
        b64[b64_len] = '\0';
    }

    // Decode
    uint8_t decoded[2048];
    size_t decoded_len = 0;
    int ret = mbedtls_base64_decode(decoded, sizeof(decoded) - 1, &decoded_len,
                                     (const uint8_t*)b64, b64_len);
    if (ret != 0) return RELAY_ERR_INVALID_CONFIG;
    decoded[decoded_len] = '\0';

    const char* json = (const char*)decoded;

    // Extract org_data fields from "nats" → "org_data"
    const char* org_data = strstr(json, "\"org_data\"");
    if (org_data) {
        json_extract_string(org_data, "org_id", org_id, org_id_cap);
        json_extract_string(org_data, "api_key_id", device_id, device_id_cap);
        json_extract_string(org_data, "env", env, env_cap);
    }

    return RELAY_OK;
}

} // namespace internal
} // namespace relay

#endif // RELAY_JWT_PARSER_H
