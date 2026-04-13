#ifndef ESPIDF_NATS_NKEY_H
#define ESPIDF_NATS_NKEY_H

/**
 * NATS NKey utilities for JWT authentication.
 *
 * NKeys are Ed25519 keys encoded using a custom base32 format with type prefixes
 * and CRC16 checksums (as defined by the NATS project).
 *
 * Provides:
 * - nkey_decode_seed(): decode an NKey seed string to raw Ed25519 private key
 * - nkey_encode_public(): encode a raw Ed25519 public key to NKey string
 * - nkey_sign(): high-level sign + encode for NATS CONNECT auth
 */

#include <string.h>
#include <stdint.h>
#include <mbedtls/base64.h>
#include "ed25519.h"

namespace NATSNKey {

// NKey prefix bytes: base32 alphabet index shifted left by 3 so the top 5 bits
// of the raw byte produce the correct base32 character when encoded.
static const uint8_t PREFIX_BYTE_SEED     = 18 << 3; // 'S' = 0x90
static const uint8_t PREFIX_BYTE_SERVER   = 13 << 3; // 'N' = 0x68
static const uint8_t PREFIX_BYTE_CLUSTER  =  2 << 3; // 'C' = 0x10
static const uint8_t PREFIX_BYTE_OPERATOR = 14 << 3; // 'O' = 0x70
static const uint8_t PREFIX_BYTE_ACCOUNT  =  0;      // 'A' = 0x00
static const uint8_t PREFIX_BYTE_USER     = 20 << 3; // 'U' = 0xA0

// --- Base32 encode/decode (RFC 4648, no padding) ---

static const char _b32_alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ234567";

static inline int _b32_decode(uint8_t *out, size_t out_cap, size_t *out_len,
                               const char *in, size_t in_len) {
    size_t bits = 0, buffer = 0, olen = 0;
    for (size_t i = 0; i < in_len; i++) {
        char c = in[i];
        uint8_t val;
        if (c >= 'A' && c <= 'Z') val = c - 'A';
        else if (c >= '2' && c <= '7') val = c - '2' + 26;
        else if (c >= 'a' && c <= 'z') val = c - 'a'; // lowercase tolerance
        else if (c == '=') continue; // padding
        else return -1; // invalid character

        buffer = (buffer << 5) | val;
        bits += 5;
        if (bits >= 8) {
            bits -= 8;
            if (olen >= out_cap) return -1;
            out[olen++] = (uint8_t)(buffer >> bits);
            buffer &= (1 << bits) - 1;
        }
    }
    *out_len = olen;
    return 0;
}

static inline int _b32_encode(char *out, size_t out_cap, size_t *out_len,
                               const uint8_t *in, size_t in_len) {
    size_t bits = 0, buffer = 0, olen = 0;
    for (size_t i = 0; i < in_len; i++) {
        buffer = (buffer << 8) | in[i];
        bits += 8;
        while (bits >= 5) {
            bits -= 5;
            if (olen >= out_cap) return -1;
            out[olen++] = _b32_alphabet[(buffer >> bits) & 0x1f];
            buffer &= (1 << bits) - 1;
        }
    }
    if (bits > 0) {
        if (olen >= out_cap) return -1;
        out[olen++] = _b32_alphabet[(buffer << (5 - bits)) & 0x1f];
    }
    if (olen >= out_cap) return -1;
    out[olen] = '\0';
    *out_len = olen;
    return 0;
}

// --- CRC16 (NATS uses CRC-16/XMODEM: init 0x0000, polynomial 0x1021) ---

static inline uint16_t _crc16(const uint8_t *data, size_t len) {
    uint16_t crc = 0x0000;
    for (size_t i = 0; i < len; i++) {
        crc ^= (uint16_t)data[i] << 8;
        for (int j = 0; j < 8; j++) {
            if (crc & 0x8000)
                crc = (crc << 1) ^ 0x1021;
            else
                crc <<= 1;
        }
        crc &= 0xFFFF;
    }
    return crc;
}

/**
 * Decode an NKey seed string to raw 32-byte Ed25519 seed.
 *
 * @param seed_str NKey seed string (starts with 'S', e.g., "SUAM...")
 * @param raw_seed Output: 32-byte Ed25519 private key seed
 * @param key_type Output: key type prefix byte (e.g., PREFIX_BYTE_USER)
 * @return 0 on success, -1 on error
 */
static inline int decode_seed(const char *seed_str, uint8_t *raw_seed, uint8_t *key_type) {
    size_t slen = strlen(seed_str);
    if (slen < 4) return -1;

    // Decode base32
    uint8_t decoded[64];
    size_t decoded_len = 0;
    if (_b32_decode(decoded, sizeof(decoded), &decoded_len, seed_str, slen) != 0)
        return -1;

    // Must be: 2 prefix bytes + 32 seed bytes + 2 CRC bytes = 36
    if (decoded_len != 36) return -1;

    // Verify CRC16 over prefix + seed (first 34 bytes)
    uint16_t expected_crc = (uint16_t)decoded[34] | ((uint16_t)decoded[35] << 8);
    uint16_t actual_crc = _crc16(decoded, 34);
    if (expected_crc != actual_crc) return -1;

    // Seed encoding: byte0 = PREFIX_BYTE_SEED | (key_type_prefix >> 5)
    //                byte1 = (key_type_prefix & 0x1F) << 3
    // So: byte0 top 5 bits = seed indicator, byte0 low 3 bits + byte1 top 5 bits = key type
    uint8_t b0 = decoded[0];
    uint8_t b1 = decoded[1];

    // Verify seed prefix: top 5 bits of b0 must match PREFIX_BYTE_SEED
    if ((b0 & 0xF8) != PREFIX_BYTE_SEED) return -1; // Not a seed

    // Extract key type from low 3 bits of b0 and top 5 bits of b1
    *key_type = ((b0 & 0x07) << 5) | ((b1 & 0xF8) >> 3);

    // Extract 32-byte seed (bytes 2..33)
    memcpy(raw_seed, decoded + 2, 32);

    // Secure zero decoded buffer
    memset(decoded, 0, sizeof(decoded));
    return 0;
}

/**
 * Encode a raw 32-byte Ed25519 public key to NKey public key string.
 *
 * @param raw_pk Input: 32-byte Ed25519 public key
 * @param key_type Key type prefix byte (e.g., PREFIX_BYTE_USER for "U..." keys)
 * @param out Output: NKey public key string (null-terminated, needs ~60 bytes)
 * @param out_cap Output buffer capacity
 * @return 0 on success, -1 on error
 */
static inline int encode_public(const uint8_t *raw_pk, uint8_t key_type,
                                 char *out, size_t out_cap) {
    // Public key encoding: 1 prefix byte + 32 key bytes + 2 CRC bytes = 35
    uint8_t raw[35];
    raw[0] = key_type; // e.g., PREFIX_BYTE_USER = 0xA0
    memcpy(raw + 1, raw_pk, 32);

    uint16_t crc = _crc16(raw, 33);
    raw[33] = (uint8_t)(crc & 0xFF);
    raw[34] = (uint8_t)(crc >> 8);

    size_t encoded_len = 0;
    if (_b32_encode(out, out_cap, &encoded_len, raw, 35) != 0)
        return -1;

    memset(raw, 0, sizeof(raw));
    return 0;
}

/**
 * High-level: sign data with an NKey seed and produce base64 signature + NKey public key.
 *
 * This is the function to call for NATS JWT authentication:
 * 1. Decodes the NKey seed to Ed25519 private key
 * 2. Derives the Ed25519 public key
 * 3. Signs the data (server nonce) with Ed25519
 * 4. Base64-encodes the signature
 * 5. Encodes the public key as an NKey string
 *
 * @param nkey_seed NKey seed string (e.g., "SUAM...")
 * @param data Data to sign (typically the server nonce from INFO)
 * @param data_len Length of data to sign
 * @param sig_b64 Output: base64-encoded signature (needs ~90 bytes)
 * @param sig_b64_cap Capacity of sig_b64 buffer
 * @param nkey_pub Output: NKey public key string (needs ~60 bytes)
 * @param nkey_pub_cap Capacity of nkey_pub buffer
 * @return 0 on success, -1 on error
 */
static inline int sign(const char *nkey_seed, const uint8_t *data, size_t data_len,
                        char *sig_b64, size_t sig_b64_cap,
                        char *nkey_pub, size_t nkey_pub_cap) {
    uint8_t raw_seed[32];
    uint8_t key_type;

    // Decode NKey seed
    if (decode_seed(nkey_seed, raw_seed, &key_type) != 0)
        return -1;

    // Derive keypair
    uint8_t pk[32], sk[64];
    NATSEd25519::seed_keypair(pk, sk, raw_seed);

    // Sign the data
    uint8_t sig[64];
    NATSEd25519::sign_detached(sig, data, data_len, sk);

    // Base64-encode the signature
    size_t b64_len = 0;
    if (mbedtls_base64_encode((unsigned char *)sig_b64, sig_b64_cap, &b64_len, sig, 64) != 0) {
        memset(raw_seed, 0, sizeof(raw_seed));
        memset(sk, 0, sizeof(sk));
        memset(sig, 0, sizeof(sig));
        return -1;
    }
    sig_b64[b64_len] = '\0';

    // Encode public key as NKey string
    // Use the key_type from the seed to determine the public key prefix
    // Seed key_type is the raw prefix value; for public encoding we use it directly
    if (encode_public(pk, key_type, nkey_pub, nkey_pub_cap) != 0) {
        memset(raw_seed, 0, sizeof(raw_seed));
        memset(sk, 0, sizeof(sk));
        memset(sig, 0, sizeof(sig));
        return -1;
    }

    // Secure zero secrets
    memset(raw_seed, 0, sizeof(raw_seed));
    memset(sk, 0, sizeof(sk));
    memset(sig, 0, sizeof(sig));

    return 0;
}

} // namespace NATSNKey

#endif // ESPIDF_NATS_NKEY_H
