#ifndef RELAY_MSGPACK_TO_JSON_H
#define RELAY_MSGPACK_TO_JSON_H

/**
 * Msgpack to cJSON decoder.
 * Parses a msgpack binary buffer and returns a cJSON object tree.
 * Caller owns the returned cJSON* and must call cJSON_Delete().
 */

#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <stdlib.h>
#include "cJSON.h"

namespace relay {
namespace internal {

class MsgpackToJson {
public:
    // Decode msgpack buffer into cJSON tree. Returns NULL on error.
    // Caller must cJSON_Delete() the result.
    static cJSON* decode(const uint8_t* data, size_t len) {
        if (!data || len == 0) return NULL;
        const uint8_t* p = data;
        const uint8_t* end = data + len;
        return read_value(p, end);
    }

private:
    static cJSON* read_value(const uint8_t*& p, const uint8_t* end) {
        if (p >= end) return NULL;
        uint8_t b = *p++;

        // Positive fixint (0x00 - 0x7f)
        if (b <= 0x7f) {
            return cJSON_CreateNumber((double)b);
        }
        // Fixmap (0x80 - 0x8f)
        if ((b & 0xf0) == 0x80) {
            return read_map(b & 0x0f, p, end);
        }
        // Fixarray (0x90 - 0x9f)
        if ((b & 0xf0) == 0x90) {
            return read_array(b & 0x0f, p, end);
        }
        // Fixstr (0xa0 - 0xbf)
        if ((b & 0xe0) == 0xa0) {
            return read_str(b & 0x1f, p, end);
        }
        // Negative fixint (0xe0 - 0xff)
        if (b >= 0xe0) {
            return cJSON_CreateNumber((double)(int8_t)b);
        }

        switch (b) {
            case 0xc0: return cJSON_CreateNull();
            case 0xc2: return cJSON_CreateBool(0);
            case 0xc3: return cJSON_CreateBool(1);

            // uint8
            case 0xcc: {
                if (p >= end) return NULL;
                uint8_t v = *p++;
                return cJSON_CreateNumber((double)v);
            }
            // uint16
            case 0xcd: {
                if (p + 2 > end) return NULL;
                uint16_t v = ((uint16_t)p[0] << 8) | p[1];
                p += 2;
                return cJSON_CreateNumber((double)v);
            }
            // uint32
            case 0xce: {
                if (p + 4 > end) return NULL;
                uint32_t v = read_u32(p);
                return cJSON_CreateNumber((double)v);
            }
            // uint64
            case 0xcf: {
                if (p + 8 > end) return NULL;
                uint64_t v = read_u64(p);
                return cJSON_CreateNumber((double)v);
            }
            // int8
            case 0xd0: {
                if (p >= end) return NULL;
                int8_t v = (int8_t)*p++;
                return cJSON_CreateNumber((double)v);
            }
            // int16
            case 0xd1: {
                if (p + 2 > end) return NULL;
                int16_t v = (int16_t)(((uint16_t)p[0] << 8) | p[1]);
                p += 2;
                return cJSON_CreateNumber((double)v);
            }
            // int32
            case 0xd2: {
                if (p + 4 > end) return NULL;
                int32_t v = (int32_t)read_u32(p);
                return cJSON_CreateNumber((double)v);
            }
            // int64
            case 0xd3: {
                if (p + 8 > end) return NULL;
                int64_t v = (int64_t)read_u64(p);
                return cJSON_CreateNumber((double)v);
            }
            // float32
            case 0xca: {
                if (p + 4 > end) return NULL;
                uint32_t bits = read_u32(p);
                float v;
                memcpy(&v, &bits, 4);
                return cJSON_CreateNumber((double)v);
            }
            // float64
            case 0xcb: {
                if (p + 8 > end) return NULL;
                uint64_t bits = read_u64(p);
                double v;
                memcpy(&v, &bits, 8);
                return cJSON_CreateNumber(v);
            }
            // str8
            case 0xd9: {
                if (p >= end) return NULL;
                uint8_t len = *p++;
                return read_str(len, p, end);
            }
            // str16
            case 0xda: {
                if (p + 2 > end) return NULL;
                uint16_t len = ((uint16_t)p[0] << 8) | p[1];
                p += 2;
                return read_str(len, p, end);
            }
            // str32
            case 0xdb: {
                if (p + 4 > end) return NULL;
                uint32_t len = read_u32(p);
                return read_str(len, p, end);
            }
            // map16
            case 0xde: {
                if (p + 2 > end) return NULL;
                uint16_t count = ((uint16_t)p[0] << 8) | p[1];
                p += 2;
                return read_map(count, p, end);
            }
            // map32
            case 0xdf: {
                if (p + 4 > end) return NULL;
                uint32_t count = read_u32(p);
                return read_map(count, p, end);
            }
            // array16
            case 0xdc: {
                if (p + 2 > end) return NULL;
                uint16_t count = ((uint16_t)p[0] << 8) | p[1];
                p += 2;
                return read_array(count, p, end);
            }
            // array32
            case 0xdd: {
                if (p + 4 > end) return NULL;
                uint32_t count = read_u32(p);
                return read_array(count, p, end);
            }
            // bin8, bin16, bin32 — treat as null (we don't handle raw binary in JSON)
            case 0xc4: { if (p >= end) return NULL; uint8_t n = *p++; p += n; return cJSON_CreateNull(); }
            case 0xc5: { if (p + 2 > end) return NULL; uint16_t n = ((uint16_t)p[0] << 8) | p[1]; p += 2 + n; return cJSON_CreateNull(); }
            case 0xc6: { if (p + 4 > end) return NULL; uint32_t n = read_u32(p); p += n; return cJSON_CreateNull(); }

            default:
                return NULL; // unsupported type
        }
    }

    static cJSON* read_str(uint32_t len, const uint8_t*& p, const uint8_t* end) {
        if (p + len > end) return NULL;
        char* s = (char*)malloc(len + 1);
        if (!s) return NULL;
        memcpy(s, p, len);
        s[len] = '\0';
        p += len;
        cJSON* item = cJSON_CreateString(s);
        free(s);
        return item;
    }

    static cJSON* read_map(uint32_t count, const uint8_t*& p, const uint8_t* end) {
        cJSON* obj = cJSON_CreateObject();
        if (!obj) return NULL;
        for (uint32_t i = 0; i < count; i++) {
            // Key must be string
            if (p >= end) { cJSON_Delete(obj); return NULL; }
            uint8_t kb = *p;
            uint32_t key_len = 0;
            if ((kb & 0xe0) == 0xa0) { p++; key_len = kb & 0x1f; }
            else if (kb == 0xd9 && p + 1 < end) { p++; key_len = *p++; }
            else if (kb == 0xda && p + 2 < end) { p++; key_len = ((uint16_t)p[0] << 8) | p[1]; p += 2; }
            else { cJSON_Delete(obj); return NULL; }

            if (p + key_len > end) { cJSON_Delete(obj); return NULL; }
            char* key = (char*)malloc(key_len + 1);
            if (!key) { cJSON_Delete(obj); return NULL; }
            memcpy(key, p, key_len);
            key[key_len] = '\0';
            p += key_len;

            cJSON* val = read_value(p, end);
            if (!val) { free(key); cJSON_Delete(obj); return NULL; }
            cJSON_AddItemToObject(obj, key, val);
            free(key);
        }
        return obj;
    }

    static cJSON* read_array(uint32_t count, const uint8_t*& p, const uint8_t* end) {
        cJSON* arr = cJSON_CreateArray();
        if (!arr) return NULL;
        for (uint32_t i = 0; i < count; i++) {
            cJSON* val = read_value(p, end);
            if (!val) { cJSON_Delete(arr); return NULL; }
            cJSON_AddItemToArray(arr, val);
        }
        return arr;
    }

    static uint32_t read_u32(const uint8_t*& p) {
        uint32_t v = ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
        p += 4;
        return v;
    }

    static uint64_t read_u64(const uint8_t*& p) {
        uint64_t hi = read_u32(p);
        uint64_t lo = read_u32(p);
        return (hi << 32) | lo;
    }
};

} // namespace internal
} // namespace relay

#endif // RELAY_MSGPACK_TO_JSON_H
