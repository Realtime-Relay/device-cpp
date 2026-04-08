#ifndef TEST_JWT_PARSER_H
#define TEST_JWT_PARSER_H

#include <esp_log.h>
#include "relay/internal/jwt_parser.h"

static void test_jwt_parser() {
    // This is a real JWT structure (base64url encoded payload)
    // Payload: {"sub":"UBLCAVRRIK2I67XXUYDB3W3JT5KCEG5ALH7CFEHCNPQYQFP5WH33OFZXJ",
    //           "nats":{"org_data":{"org_id":"69c79f341f8c2be1edf9f4ce","env":"production"}}}
    const char* jwt =
        "eyJ0eXAiOiJKV1QiLCJhbGciOiJlZDI1NTE5LW5rZXkifQ."
        "eyJhdWQiOiJOQVRTIiwibmFtZSI6IjY5ZDYxOTdhY2QzZmY1Mjg1YmJhYzY0ZSIsInN1YiI6IlVC"
        "TENBVlJSSzJJNjdYWFVZREIzVzNKVDVLQ0VHNUFMSDdDRkVIQ05QUVlRRlA1V0gzM09GWlhKIiwi"
        "bmF0cyI6eyJkYXRhIjotMSwicGF5bG9hZCI6LTEsInN1YnMiOi0xLCJwdWIiOnsiZGVueSI6WyI-"
        "Il19LCJzdWIiOnsiZGVueSI6WyI-Il19LCJvcmdfZGF0YSI6eyJvcmdfaWQiOiI2OWM3OWYzNDFm"
        "OGMyYmUxZWRmOWY0Y2UiLCJ2YWxpZGl0eV9rZXkiOiJjYmIyODNhNi03MmUxLTRiZjYtYjhlOS1m"
        "NGJmNGMxNzAwMjYiLCJyb2xlIjoiREVWSUNFIiwiYXBpX2tleV9pZCI6IjY5ZDYxOTdhY2QzZmY1"
        "Mjg1YmJhYzY0ZSIsImVudiI6InByb2R1Y3Rpb24iLCJpZGVudCI6ImVzcC10ZXN0In0sImlzc3Vl"
        "cl9hY2NvdW50IjoiQURFRUxRTTJQU0VTQ0xRM1dUNVRJWlAyNEFURUlJWTJTTlo0QkhMSjY1UU5D"
        "R0pMM1pKTlFRVUwiLCJ0eXBlIjoidXNlciIsInZlcnNpb24iOjJ9LCJpc3MiOiJBREVFTFFNMlBT"
        "RVNDTFEZV1Q1VElaUDI0QVRFSUlZMlNOWjRCSExKNjVRTkNHSkwzWkpOUVFVTCIsImlhdCI6MTc3"
        "NTYzODkwNiwianRpIjoiZ3hiZUUxUmsrV1c4VXlFZFg0K2FuS3o4T0tFNFZybzdBQ3VRR0hiMGFU"
        "T3ZVWE1DSWlNRWF6Wm9CQW5lV1ZRL0hmZ1loZ2psbjNWOUdBK2JpMjFrNnc9PSJ9."
        "WwQ-w9p32XYPNO80OrenloCnQW27mpfL9a_0KEVSvqlfhAHQ70TRHY_P29_DYPNjsVfXTINQF-g_Lh2IfOQOCg";

    char org_id[64] = {0};
    char device_id[64] = {0};
    char env[16] = {0};

    TEST("jwt_parser - parse real JWT");
    relay_err_t err = relay::internal::parse_jwt(jwt, org_id, sizeof(org_id),
                                                  device_id, sizeof(device_id),
                                                  env, sizeof(env));
    ASSERT_ERR(err, RELAY_OK, "parse returns OK");
    ASSERT_EQ(org_id, "69c79f341f8c2be1edf9f4ce", "org_id extracted");
    ASSERT_EQ(env, "production", "env extracted");

    // device_id should be the "sub" field
    // Just check it starts with "U" (NKey public key prefix)
    ASSERT_ERR(device_id[0] == 'U' ? RELAY_OK : RELAY_ERR_VALIDATION,
               RELAY_OK, "device_id starts with U");

    TEST("jwt_parser - null JWT");
    err = relay::internal::parse_jwt(nullptr, org_id, sizeof(org_id),
                                      device_id, sizeof(device_id), env, sizeof(env));
    ASSERT_ERR(err, RELAY_ERR_INVALID_CONFIG, "null JWT returns error");

    TEST("jwt_parser - invalid JWT");
    err = relay::internal::parse_jwt("not.a.jwt", org_id, sizeof(org_id),
                                      device_id, sizeof(device_id), env, sizeof(env));
    // Should fail on base64 decode
    ASSERT_ERR(err != RELAY_OK ? RELAY_ERR_INVALID_CONFIG : RELAY_OK,
               RELAY_ERR_INVALID_CONFIG, "invalid JWT returns error");
}

#endif // TEST_JWT_PARSER_H
