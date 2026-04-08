#ifndef RELAY_MSGPACK_H
#define RELAY_MSGPACK_H

/**
 * Minimal msgpack encoder for Relay SDK.
 * Only encodes what we need: maps with string keys and
 * values of type number, string, boolean, null, or nested JSON-as-string.
 *
 * This is NOT a full msgpack implementation - just enough for telemetry/events.
 */

#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <math.h>

namespace relay {
namespace internal {

class MsgpackWriter {
public:
    MsgpackWriter(uint8_t* buf, size_t cap)
        : buf_(buf), cap_(cap), pos_(0), error_(false) {}

    // Start a map with N key-value pairs
    void write_map(uint32_t n) {
        if (n <= 15) {
            write_byte(0x80 | (uint8_t)n);
        } else if (n <= 0xFFFF) {
            write_byte(0xde);
            write_byte((uint8_t)(n >> 8));
            write_byte((uint8_t)n);
        } else {
            write_byte(0xdf);
            write_u32(n);
        }
    }

    // Write a string (key or value)
    void write_str(const char* s) {
        if (!s) { write_nil(); return; }
        size_t len = strlen(s);
        if (len <= 31) {
            write_byte(0xa0 | (uint8_t)len);
        } else if (len <= 0xFF) {
            write_byte(0xd9);
            write_byte((uint8_t)len);
        } else if (len <= 0xFFFF) {
            write_byte(0xda);
            write_byte((uint8_t)(len >> 8));
            write_byte((uint8_t)len);
        } else {
            error_ = true;
            return;
        }
        write_bytes((const uint8_t*)s, len);
    }

    // Write a double (float64)
    void write_double(double v) {
        write_byte(0xcb);
        uint64_t bits;
        memcpy(&bits, &v, 8);
        // Big-endian
        for (int i = 7; i >= 0; i--) {
            write_byte((uint8_t)(bits >> (i * 8)));
        }
    }

    // Write an integer
    void write_int(int64_t v) {
        if (v >= 0 && v <= 127) {
            write_byte((uint8_t)v);
        } else if (v < 0 && v >= -32) {
            write_byte((uint8_t)(0xe0 | (v & 0x1f)));
        } else if (v >= 0 && v <= 0xFF) {
            write_byte(0xcc);
            write_byte((uint8_t)v);
        } else if (v >= 0 && v <= 0xFFFF) {
            write_byte(0xcd);
            write_byte((uint8_t)(v >> 8));
            write_byte((uint8_t)v);
        } else if (v >= 0 && v <= 0xFFFFFFFF) {
            write_byte(0xce);
            write_u32((uint32_t)v);
        } else if (v >= 0) {
            write_byte(0xcf);
            write_u64((uint64_t)v);
        } else if (v >= -128) {
            write_byte(0xd0);
            write_byte((uint8_t)(int8_t)v);
        } else if (v >= -32768) {
            write_byte(0xd1);
            write_byte((uint8_t)((int16_t)v >> 8));
            write_byte((uint8_t)v);
        } else if (v >= -2147483648LL) {
            write_byte(0xd2);
            write_u32((uint32_t)(int32_t)v);
        } else {
            write_byte(0xd3);
            write_u64((uint64_t)v);
        }
    }

    void write_bool(bool v) {
        write_byte(v ? 0xc3 : 0xc2);
    }

    void write_nil() {
        write_byte(0xc0);
    }

    // Write raw bytes (for pre-encoded msgpack or bin data)
    void write_raw(const uint8_t* data, size_t len) {
        write_bytes(data, len);
    }

    // Write a single raw byte
    void write_raw_byte(uint8_t b) {
        write_byte(b);
    }

    size_t size() const { return pos_; }
    bool has_error() const { return error_; }
    const uint8_t* data() const { return buf_; }

private:
    void write_byte(uint8_t b) {
        if (pos_ < cap_) {
            buf_[pos_++] = b;
        } else {
            error_ = true;
        }
    }

    void write_bytes(const uint8_t* data, size_t len) {
        if (pos_ + len <= cap_) {
            memcpy(buf_ + pos_, data, len);
            pos_ += len;
        } else {
            error_ = true;
        }
    }

    void write_u32(uint32_t v) {
        write_byte((uint8_t)(v >> 24));
        write_byte((uint8_t)(v >> 16));
        write_byte((uint8_t)(v >> 8));
        write_byte((uint8_t)v);
    }

    void write_u64(uint64_t v) {
        write_u32((uint32_t)(v >> 32));
        write_u32((uint32_t)v);
    }

    uint8_t* buf_;
    size_t cap_;
    size_t pos_;
    bool error_;
};

} // namespace internal
} // namespace relay

#endif // RELAY_MSGPACK_H
