#ifndef RELAY_ERRORS_H
#define RELAY_ERRORS_H

typedef enum {
    RELAY_OK = 0,
    RELAY_ERR_BUFFERED,            // Deprecated: no longer returned. The
                                   // async publisher queues silently when
                                   // offline; callers see RELAY_OK on enqueue.
                                   // Kept for ABI compatibility.
    RELAY_ERR_NOT_CONNECTED,
    RELAY_ERR_TIMEOUT,
    RELAY_ERR_VALIDATION,
    RELAY_ERR_DUPLICATE_LISTENER,
    RELAY_ERR_AUTH_FAILED,
    RELAY_ERR_NKEY_INVALID,
    RELAY_ERR_CONNECT_FAILED,
    RELAY_ERR_PUBLISH_FAILED,
    RELAY_ERR_SUBSCRIBE_FAILED,
    RELAY_ERR_BUFFER_FULL,
    RELAY_ERR_SCHEMA_FETCH_FAILED,
    RELAY_ERR_INVALID_CONFIG,
    RELAY_ERR_PAYLOAD_TOO_LARGE,
    RELAY_ERR_INTERNAL             // Allocation / FreeRTOS primitive create failure
} relay_err_t;

typedef enum {
    RELAY_MODE_PRODUCTION = 0,
    RELAY_MODE_TEST
} relay_mode_t;

typedef enum {
    RELAY_STATUS_CONNECTED = 0,
    RELAY_STATUS_DISCONNECTED,
    RELAY_STATUS_RECONNECTING,
    RELAY_STATUS_RECONNECTED,
    RELAY_STATUS_AUTH_FAILED,
    RELAY_STATUS_RECONNECT_FAILED
} relay_connection_status_t;

typedef enum {
    RELAY_FIELD_NUMBER = 0,
    RELAY_FIELD_STRING,
    RELAY_FIELD_BOOLEAN,
    RELAY_FIELD_JSON
} relay_field_type_t;

#endif // RELAY_ERRORS_H
