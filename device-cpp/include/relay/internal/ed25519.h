#ifndef ESPIDF_NATS_ED25519_H
#define ESPIDF_NATS_ED25519_H

/**
 * Minimal Ed25519 implementation for NATS NKey authentication.
 *
 * Based on the TweetNaCl public domain implementation by Daniel J. Bernstein,
 * Tanja Lange, Peter Schwabe, and Bo-Yin Yang.
 *
 * Uses mbedtls message digest API for SHA-512 (available via ESP-IDF mbedtls component).
 *
 * Public API (in NATSEd25519 namespace):
 * - seed_keypair(pk, sk, seed): derive Ed25519 keypair from 32-byte seed
 * - sign_detached(sig, m, mlen, sk): produce 64-byte Ed25519 signature
 */

#include <string.h>
#include <stdint.h>
#include <mbedtls/md.h>

// lwip's <ctype.h> (pulled transitively via espidf_nats -> lwip/sockets.h)
// #defines short names like _X, _L, _S as ctype masks, which collide with
// the TweetNaCl-style identifiers below. Undef them in this TU.
#undef _U
#undef _L
#undef _N
#undef _S
#undef _P
#undef _C
#undef _X
#undef _B

namespace NATSEd25519 {

// Field element: 16 limbs of int64_t (TweetNaCl representation)
typedef int64_t gf[16];

static const gf _gf0 = {0};
static const gf _gf1 = {1};
static const gf _D = {0x78a3, 0x1359, 0x4dca, 0x75eb, 0xd8ab, 0x4141, 0x0a4d, 0x0070,
                       0xe898, 0x7779, 0x4079, 0x8cc7, 0xfe73, 0x2b6f, 0x6cee, 0x5203};
static const gf _D2 = {0xf159, 0x26b2, 0x9b94, 0xebd6, 0xb156, 0x8283, 0x149a, 0x00e0,
                        0xd130, 0xeef3, 0x80f2, 0x198e, 0xfce7, 0x56df, 0xd9dc, 0x2406};
static const gf _X = {0xd51a, 0x8f25, 0x2d60, 0xc956, 0xa7b2, 0x9525, 0xc760, 0x692c,
                       0xdc5c, 0xfdd6, 0xe231, 0xc0a4, 0x53fe, 0xcd6e, 0x36d3, 0x2169};
static const gf _Y = {0x6658, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666,
                       0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666};
static const gf _I = {0xa0b0, 0x4a0e, 0x1b27, 0xc4ee, 0xe478, 0xad2f, 0x1806, 0x2f43,
                       0xd7a7, 0x3dfb, 0x0099, 0x2b4d, 0xdf0b, 0x4fc1, 0x2480, 0x2b83};

static const uint8_t _L[32] = {
    0xed, 0xd3, 0xf5, 0x5c, 0x1a, 0x63, 0x12, 0x58, 0xd6, 0x9c, 0xf7, 0xa2,
    0xde, 0xf9, 0xde, 0x14, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x10};

// --- Low-level field arithmetic ---

static inline void _set25519(gf r, const gf a) {
    for (int i = 0; i < 16; i++) r[i] = a[i];
}

static inline void _car25519(gf o) {
    int64_t c;
    for (int i = 0; i < 16; i++) {
        o[i] += (1LL << 16);
        c = o[i] >> 16;
        o[(i + 1) * (i < 15)] += c - 1 + 37 * (c - 1) * (i == 15);
        o[i] -= c << 16;
    }
}

static inline void _sel25519(gf p, gf q, int b) {
    int64_t t, c = ~(b - 1);
    for (int i = 0; i < 16; i++) {
        t = c & (p[i] ^ q[i]);
        p[i] ^= t;
        q[i] ^= t;
    }
}

static inline void _pack25519(uint8_t *o, const gf n) {
    int i, j;
    int64_t b;
    gf m, t;
    _set25519(t, n);
    _car25519(t);
    _car25519(t);
    _car25519(t);
    for (j = 0; j < 2; j++) {
        m[0] = t[0] - 0xffed;
        for (i = 1; i < 15; i++) {
            m[i] = t[i] - 0xffff - ((m[i - 1] >> 16) & 1);
            m[i - 1] &= 0xffff;
        }
        m[15] = t[15] - 0x7fff - ((m[14] >> 16) & 1);
        b = (m[15] >> 16) & 1;
        m[14] &= 0xffff;
        _sel25519(t, m, 1 - (int)b);
    }
    for (i = 0; i < 16; i++) {
        o[2 * i] = (uint8_t)(t[i] & 0xff);
        o[2 * i + 1] = (uint8_t)(t[i] >> 8);
    }
}

static inline int _par25519(const gf a) {
    uint8_t d[32];
    _pack25519(d, a);
    return d[0] & 1;
}

static inline void _unpack25519(gf o, const uint8_t *n) {
    for (int i = 0; i < 16; i++)
        o[i] = n[2 * i] + ((int64_t)n[2 * i + 1] << 8);
    o[15] &= 0x7fff;
}

static inline void _A(gf o, const gf a, const gf b) {
    for (int i = 0; i < 16; i++) o[i] = a[i] + b[i];
}

static inline void _Z(gf o, const gf a, const gf b) {
    for (int i = 0; i < 16; i++) o[i] = a[i] - b[i];
}

static inline void _M(gf o, const gf a, const gf b) {
    int64_t t[31];
    for (int i = 0; i < 31; i++) t[i] = 0;
    for (int i = 0; i < 16; i++)
        for (int j = 0; j < 16; j++)
            t[i + j] += a[i] * b[j];
    for (int i = 0; i < 15; i++) t[i] += 38 * t[i + 16];
    for (int i = 0; i < 16; i++) o[i] = t[i];
    _car25519(o);
    _car25519(o);
}

static inline void _S(gf o, const gf a) {
    _M(o, a, a);
}

static inline void _inv25519(gf o, const gf a) {
    gf c;
    _set25519(c, a);
    for (int i = 253; i >= 0; i--) {
        _S(c, c);
        if (i != 2 && i != 4) _M(c, c, a);
    }
    _set25519(o, c);
}

static inline void _pow2523(gf o, const gf i_val) {
    gf c;
    _set25519(c, i_val);
    for (int a = 250; a >= 0; a--) {
        _S(c, c);
        if (a != 1) _M(c, c, i_val);
    }
    _set25519(o, c);
}

static inline int _vn(const uint8_t *x, const uint8_t *y, int n) {
    uint32_t d = 0;
    for (int i = 0; i < n; i++) d |= x[i] ^ y[i];
    return (1 & ((d - 1) >> 8)) - 1;
}

static inline int _neq25519(const gf a, const gf b) {
    uint8_t c[32], d[32];
    _pack25519(c, a);
    _pack25519(d, b);
    return _vn(c, d, 32);
}

// --- SHA-512 wrappers using mbedtls md API (compatible with ESP-IDF v5+ and v6+) ---

static inline void _sha512(uint8_t *out, const uint8_t *m, size_t n) {
    const mbedtls_md_info_t *md_info = mbedtls_md_info_from_type(MBEDTLS_MD_SHA512);
    mbedtls_md(md_info, m, n, out);
}

static inline void _sha512_2(uint8_t *out, const uint8_t *m1, size_t n1,
                              const uint8_t *m2, size_t n2) {
    const mbedtls_md_info_t *md_info = mbedtls_md_info_from_type(MBEDTLS_MD_SHA512);
    mbedtls_md_context_t ctx;
    mbedtls_md_init(&ctx);
    mbedtls_md_setup(&ctx, md_info, 0);
    mbedtls_md_starts(&ctx);
    mbedtls_md_update(&ctx, m1, n1);
    mbedtls_md_update(&ctx, m2, n2);
    mbedtls_md_finish(&ctx, out);
    mbedtls_md_free(&ctx);
}

static inline void _sha512_3(uint8_t *out, const uint8_t *m1, size_t n1,
                              const uint8_t *m2, size_t n2,
                              const uint8_t *m3, size_t n3) {
    const mbedtls_md_info_t *md_info = mbedtls_md_info_from_type(MBEDTLS_MD_SHA512);
    mbedtls_md_context_t ctx;
    mbedtls_md_init(&ctx);
    mbedtls_md_setup(&ctx, md_info, 0);
    mbedtls_md_starts(&ctx);
    mbedtls_md_update(&ctx, m1, n1);
    mbedtls_md_update(&ctx, m2, n2);
    mbedtls_md_update(&ctx, m3, n3);
    mbedtls_md_finish(&ctx, out);
    mbedtls_md_free(&ctx);
}

// --- Extended point operations ---
// Point = (X, Y, Z, T) where x=X/Z, y=Y/Z, xy=T/Z

static inline void _cswap(gf p[4], gf q[4], uint8_t b) {
    for (int i = 0; i < 4; i++)
        _sel25519(p[i], q[i], b);
}

static inline void _add(gf p[4], gf q[4]) {
    gf a, b, c, d, t, e, f, g, h;
    _Z(a, p[1], p[0]);
    _Z(t, q[1], q[0]);
    _M(a, a, t);
    _A(b, p[0], p[1]);
    _A(t, q[0], q[1]);
    _M(b, b, t);
    _M(c, p[3], q[3]);
    _M(c, c, _D2);
    _M(d, p[2], q[2]);
    _A(d, d, d);
    _Z(e, b, a);
    _Z(f, d, c);
    _A(g, d, c);
    _A(h, b, a);

    _M(p[0], e, f);
    _M(p[1], h, g);
    _M(p[2], g, f);
    _M(p[3], e, h);
}

static inline void _scalarmult(gf p[4], gf q[4], const uint8_t *s) {
    _set25519(p[0], _gf0);
    _set25519(p[1], _gf1);
    _set25519(p[2], _gf1);
    _set25519(p[3], _gf0);
    for (int i = 255; i >= 0; --i) {
        uint8_t b = (s[i / 8] >> (i & 7)) & 1;
        _cswap(p, q, b);
        _add(q, p);
        _add(p, p);
        _cswap(p, q, b);
    }
}

static inline void _scalarbase(gf p[4], const uint8_t *s) {
    gf q[4];
    _set25519(q[0], _X);
    _set25519(q[1], _Y);
    _set25519(q[2], _gf1);
    _M(q[3], _X, _Y);
    _scalarmult(p, q, s);
}

static inline void _pack(uint8_t *r, gf p[4]) {
    gf tx, ty, zi;
    _inv25519(zi, p[2]);
    _M(tx, p[0], zi);
    _M(ty, p[1], zi);
    _pack25519(r, ty);
    r[31] ^= _par25519(tx) << 7;
}

static inline void _modL(uint8_t *r, int64_t x[64]) {
    int64_t carry;
    for (int i = 63; i >= 32; --i) {
        carry = 0;
        for (int j = i - 32; j < i - 12; j++) {
            x[j] += carry - 16 * x[i] * _L[j - (i - 32)];
            carry = (x[j] + 128) >> 8;
            x[j] -= carry << 8;
        }
        x[i - 12] += carry;
        x[i] = 0;
    }
    carry = 0;
    for (int j = 0; j < 32; j++) {
        x[j] += carry - (x[31] >> 4) * _L[j];
        carry = x[j] >> 8;
        x[j] &= 255;
    }
    for (int j = 0; j < 32; j++) x[j] -= carry * _L[j];
    for (int i = 0; i < 32; i++) {
        x[i + 1] += x[i] >> 8;
        r[i] = (uint8_t)(x[i] & 255);
    }
}

static inline void _reduce(uint8_t *r) {
    int64_t x[64];
    for (int i = 0; i < 64; i++) x[i] = (uint64_t)r[i];
    for (int i = 0; i < 64; i++) r[i] = 0;
    _modL(r, x);
}

// --- Public API ---

/**
 * Derive Ed25519 keypair from 32-byte seed.
 * @param pk Output: 32-byte public key
 * @param sk Output: 64-byte secret key (seed || public key)
 * @param seed Input: 32-byte seed
 */
static inline void seed_keypair(uint8_t *pk, uint8_t *sk, const uint8_t *seed) {
    uint8_t d[64];
    gf p[4];

    _sha512(d, seed, 32);
    d[0] &= 248;
    d[31] &= 127;
    d[31] |= 64;

    _scalarbase(p, d);
    _pack(pk, p);

    memcpy(sk, seed, 32);
    memcpy(sk + 32, pk, 32);

    memset(d, 0, sizeof(d));
}

/**
 * Produce a detached Ed25519 signature.
 * @param sig Output: 64-byte signature
 * @param m Input: message to sign
 * @param mlen Input: message length
 * @param sk Input: 64-byte secret key (from seed_keypair)
 */
static inline void sign_detached(uint8_t *sig, const uint8_t *m, size_t mlen, const uint8_t *sk) {
    uint8_t d[64], h[64], r[64];
    int64_t x[64];
    gf p[4];

    _sha512(d, sk, 32);
    d[0] &= 248;
    d[31] &= 127;
    d[31] |= 64;

    // r = SHA-512(d[32..63] || m)
    _sha512_2(r, d + 32, 32, m, mlen);
    _reduce(r);

    _scalarbase(p, r);
    _pack(sig, p);

    // h = SHA-512(sig[0..31] || pk || m)
    _sha512_3(h, sig, 32, sk + 32, 32, m, mlen);
    _reduce(h);

    for (int i = 0; i < 64; i++) x[i] = 0;
    for (int i = 0; i < 32; i++) x[i] = (uint64_t)r[i];
    for (int i = 0; i < 32; i++)
        for (int j = 0; j < 32; j++)
            x[i + j] += (uint64_t)h[i] * (uint64_t)d[j];
    _modL(sig + 32, x);

    // Secure zero intermediates
    memset(d, 0, sizeof(d));
    memset(h, 0, sizeof(h));
    memset(r, 0, sizeof(r));
    memset(x, 0, sizeof(x));
}

} // namespace NATSEd25519

#endif // ESPIDF_NATS_ED25519_H
