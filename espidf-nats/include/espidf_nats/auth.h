#ifndef ESPIDF_NATS_AUTH_H
#define ESPIDF_NATS_AUTH_H

/**
 * NATS authentication configuration types.
 *
 * Supports multiple authentication methods:
 * - NATS_AUTH_NONE: No authentication
 * - NATS_AUTH_USER_PASS: Username/password authentication
 * - NATS_AUTH_TOKEN: Token-based authentication
 * - NATS_AUTH_JWT_NKEY: JWT + NKey authentication (signs server nonce with Ed25519)
 */

#include <stddef.h>

/**
 * Authentication type
 */
typedef enum {
    NATS_AUTH_NONE = 0,        // No authentication
    NATS_AUTH_USER_PASS,       // Username + password
    NATS_AUTH_TOKEN,           // Auth token
    NATS_AUTH_JWT_NKEY         // JWT + NKey seed (Ed25519 signing)
} nats_auth_type_t;

/**
 * Authentication configuration
 *
 * Usage for JWT + NKey:
 *   nats_auth_config_t auth = {};
 *   auth.type = NATS_AUTH_JWT_NKEY;
 *   auth.jwt_nkey.jwt = "eyJ0eXAiOiJKV1QiLC...";
 *   auth.jwt_nkey.nkey_seed = "SUAM...";
 *
 * Usage for user/pass:
 *   nats_auth_config_t auth = {};
 *   auth.type = NATS_AUTH_USER_PASS;
 *   auth.user_pass.user = "myuser";
 *   auth.user_pass.pass = "mypass";
 *
 * Usage for token:
 *   nats_auth_config_t auth = {};
 *   auth.type = NATS_AUTH_TOKEN;
 *   auth.token.token = "mytoken";
 *
 * IMPORTANT - Pointer Lifetime:
 *   All string pointers (jwt, nkey_seed, user, pass, token) are NOT deep-copied.
 *   The caller MUST ensure the data remains valid for the lifetime of the NATS client.
 */
typedef struct {
    nats_auth_type_t type;
    union {
        struct {
            const char* user;
            const char* pass;
        } user_pass;
        struct {
            const char* jwt;        // JWT credential string
            const char* nkey_seed;  // NKey seed (starts with 'S', e.g., "SUAM...")
        } jwt_nkey;
        struct {
            const char* token;      // Auth token string
        } token;
    };
} nats_auth_config_t;

#endif // ESPIDF_NATS_AUTH_H
