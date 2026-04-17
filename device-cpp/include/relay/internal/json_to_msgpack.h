#ifndef RELAY_JSON_TO_MSGPACK_H
#define RELAY_JSON_TO_MSGPACK_H

/**
 * cJSON object to msgpack converter.
 * Takes a cJSON* tree and serializes it to msgpack via MsgpackWriter.
 */

#include "relay/internal/msgpack.h"
#include "cJSON.h"

namespace relay {
namespace internal {

class CJsonToMsgpack {
public:
    // Convert a cJSON object tree to msgpack
    static bool convert(MsgpackWriter& w, const cJSON* item) {
        if (item == NULL) {
            w.write_nil();
            return !w.has_error();
        }

        switch (item->type & 0xFF) {
            case cJSON_False:
                w.write_bool(false);
                break;

            case cJSON_True:
                w.write_bool(true);
                break;

            case cJSON_NULL:
                w.write_nil();
                break;

            case cJSON_Number:
                // If the value is an integer (no fractional part), write as int
                if (item->valuedouble == (double)item->valueint &&
                    item->valuedouble >= -2147483648.0 && item->valuedouble <= 2147483647.0) {
                    w.write_int((int64_t)item->valueint);
                } else {
                    w.write_double(item->valuedouble);
                }
                break;

            case cJSON_String:
                w.write_str(item->valuestring);
                break;

            case cJSON_Array: {
                int count = cJSON_GetArraySize(item);
                // Write array header
                if (count <= 15) {
                    w.write_raw_byte(0x90 | (uint8_t)count);
                } else if (count <= 0xFFFF) {
                    w.write_raw_byte(0xdc);
                    w.write_raw_byte((uint8_t)(count >> 8));
                    w.write_raw_byte((uint8_t)count);
                } else {
                    w.write_raw_byte(0xdd);
                    w.write_raw_byte((uint8_t)(count >> 24));
                    w.write_raw_byte((uint8_t)(count >> 16));
                    w.write_raw_byte((uint8_t)(count >> 8));
                    w.write_raw_byte((uint8_t)count);
                }
                const cJSON* child = item->child;
                while (child) {
                    if (!convert(w, child)) return false;
                    child = child->next;
                }
                break;
            }

            case cJSON_Object: {
                int count = cJSON_GetArraySize(item);
                w.write_map((uint32_t)count);
                const cJSON* child = item->child;
                while (child) {
                    w.write_str(child->string);  // key
                    if (!convert(w, child)) return false;  // value
                    child = child->next;
                }
                break;
            }

            default:
                w.write_nil();
                break;
        }

        return !w.has_error();
    }
};

} // namespace internal
} // namespace relay

#endif // RELAY_JSON_TO_MSGPACK_H
