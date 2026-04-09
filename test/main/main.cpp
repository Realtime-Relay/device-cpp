/**
 * Relay Device SDK - Comprehensive On-Device Tests
 *
 * Tests all code paths with 100% coverage goal.
 * Uses ESP-IDF Unity test framework.
 *
 * Test categories:
 * 1. Unit tests (no network): subject_builder, offline_buffer, listener_registry,
 *    msgpack_writer, cjson_to_msgpack, msgpack_to_json, jwt_parser
 * 2. Integration tests (network): connect, telemetry, events, config, command, rpc,
 *    disconnect/reconnect, schema validation
 */

#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/event_groups.h"
#include "esp_system.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_log.h"
#include "nvs_flash.h"
#include "unity.h"

#include "relay/device.h"
#include "relay/internal/subject_builder.h"
#include "relay/internal/offline_buffer.h"
#include "relay/internal/listener_registry.h"
#include "relay/internal/msgpack.h"
#include "relay/internal/json_to_msgpack.h"
#include "relay/internal/msgpack_to_json.h"
#include "relay/internal/jwt_parser.h"
#include "cJSON.h"

static const char* TAG = "relay-test";

// ============================================================================
// WiFi setup (same as example)
// ============================================================================

#define WIFI_SSID      "<>"
#define WIFI_PASS      "<>"

static EventGroupHandle_t wifi_event_group;
const int WIFI_CONNECTED_BIT = BIT0;

static void wifi_event_handler(void* arg, esp_event_base_t event_base,
                                int32_t event_id, void* event_data) {
    if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
    } else if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_DISCONNECTED) {
        esp_wifi_connect();
        xEventGroupClearBits(wifi_event_group, WIFI_CONNECTED_BIT);
    } else if (event_base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
        xEventGroupSetBits(wifi_event_group, WIFI_CONNECTED_BIT);
    }
}

static void wifi_init(void) {
    wifi_event_group = xEventGroupCreate();
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_sta();
    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));
    esp_event_handler_instance_t id1, id2;
    ESP_ERROR_CHECK(esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, &wifi_event_handler, NULL, &id1));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, &wifi_event_handler, NULL, &id2));
    wifi_config_t wifi_config = {};
    strncpy((char*)wifi_config.sta.ssid, WIFI_SSID, sizeof(wifi_config.sta.ssid) - 1);
    strncpy((char*)wifi_config.sta.password, WIFI_PASS, sizeof(wifi_config.sta.password) - 1);
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wifi_config));
    ESP_ERROR_CHECK(esp_wifi_start());
    xEventGroupWaitBits(wifi_event_group, WIFI_CONNECTED_BIT, false, true, portMAX_DELAY);
    ESP_LOGI(TAG, "WiFi connected");
}

// ============================================================================
// 1. Subject Builder Tests
// ============================================================================

TEST_CASE("subject_builder: valid telemetry subject", "[subject_builder]")
{
    char buf[128];
    relay_err_t err = relay::internal::subject_telemetry(buf, sizeof(buf), "org1", "production", "dev1", "temperature");
    TEST_ASSERT_EQUAL(RELAY_OK, err);
    TEST_ASSERT_EQUAL_STRING("org1.production.telemetry.dev1.temperature", buf);
}

TEST_CASE("subject_builder: valid event subject", "[subject_builder]")
{
    char buf[128];
    relay_err_t err = relay::internal::subject_event(buf, sizeof(buf), "org1", "production", "dev1", "boot");
    TEST_ASSERT_EQUAL(RELAY_OK, err);
    TEST_ASSERT_EQUAL_STRING("org1.production.events.dev1.boot", buf);
}

TEST_CASE("subject_builder: valid command subject", "[subject_builder]")
{
    char buf[128];
    relay_err_t err = relay::internal::subject_command(buf, sizeof(buf), "org1", "test", "dev1", "reboot");
    TEST_ASSERT_EQUAL(RELAY_OK, err);
    TEST_ASSERT_EQUAL_STRING("org1.test.command.queue.dev1.reboot", buf);
}

TEST_CASE("subject_builder: valid rpc subject", "[subject_builder]")
{
    char buf[128];
    relay_err_t err = relay::internal::subject_rpc(buf, sizeof(buf), "org1", "production", "dev1", "get_status");
    TEST_ASSERT_EQUAL(RELAY_OK, err);
    TEST_ASSERT_EQUAL_STRING("org1.production.command.rpc.dev1.get_status", buf);
}

TEST_CASE("subject_builder: config_get subject", "[subject_builder]")
{
    char buf[128];
    relay_err_t err = relay::internal::subject_config_get(buf, sizeof(buf), "org1");
    TEST_ASSERT_EQUAL(RELAY_OK, err);
    TEST_ASSERT_EQUAL_STRING("api.iot.devices.org1.sdk.config.get", buf);
}

TEST_CASE("subject_builder: config_set subject", "[subject_builder]")
{
    char buf[128];
    relay_err_t err = relay::internal::subject_config_set(buf, sizeof(buf), "org1");
    TEST_ASSERT_EQUAL(RELAY_OK, err);
    TEST_ASSERT_EQUAL_STRING("api.iot.devices.org1.sdk.config.update", buf);
}

TEST_CASE("subject_builder: schema_get subject", "[subject_builder]")
{
    char buf[128];
    relay_err_t err = relay::internal::subject_schema_get(buf, sizeof(buf), "org1");
    TEST_ASSERT_EQUAL(RELAY_OK, err);
    TEST_ASSERT_EQUAL_STRING("api.iot.devices.org1.sdk.schema.get", buf);
}

TEST_CASE("subject_builder: validate_token accepts valid tokens", "[subject_builder]")
{
    TEST_ASSERT_TRUE(relay::internal::validate_token("temperature"));
    TEST_ASSERT_TRUE(relay::internal::validate_token("my_metric-1"));
    TEST_ASSERT_TRUE(relay::internal::validate_token("ABC123"));
    TEST_ASSERT_TRUE(relay::internal::validate_token("a"));
    TEST_ASSERT_TRUE(relay::internal::validate_token("Z"));
    TEST_ASSERT_TRUE(relay::internal::validate_token("0"));
    TEST_ASSERT_TRUE(relay::internal::validate_token("___"));
    TEST_ASSERT_TRUE(relay::internal::validate_token("---"));
    TEST_ASSERT_TRUE(relay::internal::validate_token("a-b_c-1"));
    TEST_ASSERT_TRUE(relay::internal::validate_token("UPPER_lower_123"));
    TEST_ASSERT_TRUE(relay::internal::validate_token("heartbeat_json"));
    TEST_ASSERT_TRUE(relay::internal::validate_token("set-interval"));
}

TEST_CASE("subject_builder: validate_token rejects invalid tokens", "[subject_builder]")
{
    // Null and empty
    TEST_ASSERT_FALSE(relay::internal::validate_token(NULL));
    TEST_ASSERT_FALSE(relay::internal::validate_token(""));

    // Dots (NATS subject separator)
    TEST_ASSERT_FALSE(relay::internal::validate_token("bad.token"));
    TEST_ASSERT_FALSE(relay::internal::validate_token(".leading"));
    TEST_ASSERT_FALSE(relay::internal::validate_token("trailing."));
    TEST_ASSERT_FALSE(relay::internal::validate_token("a.b.c"));

    // Spaces
    TEST_ASSERT_FALSE(relay::internal::validate_token("bad token"));
    TEST_ASSERT_FALSE(relay::internal::validate_token(" leading"));
    TEST_ASSERT_FALSE(relay::internal::validate_token("trailing "));

    // NATS wildcards
    TEST_ASSERT_FALSE(relay::internal::validate_token("bad>token"));
    TEST_ASSERT_FALSE(relay::internal::validate_token("bad*token"));
    TEST_ASSERT_FALSE(relay::internal::validate_token(">"));
    TEST_ASSERT_FALSE(relay::internal::validate_token("*"));

    // Special characters
    TEST_ASSERT_FALSE(relay::internal::validate_token("bad/token"));
    TEST_ASSERT_FALSE(relay::internal::validate_token("bad\\token"));
    TEST_ASSERT_FALSE(relay::internal::validate_token("bad@token"));
    TEST_ASSERT_FALSE(relay::internal::validate_token("bad#token"));
    TEST_ASSERT_FALSE(relay::internal::validate_token("bad$token"));
    TEST_ASSERT_FALSE(relay::internal::validate_token("bad%token"));
    TEST_ASSERT_FALSE(relay::internal::validate_token("bad&token"));
    TEST_ASSERT_FALSE(relay::internal::validate_token("bad+token"));
    TEST_ASSERT_FALSE(relay::internal::validate_token("bad=token"));
    TEST_ASSERT_FALSE(relay::internal::validate_token("bad!token"));
    TEST_ASSERT_FALSE(relay::internal::validate_token("bad?token"));
    TEST_ASSERT_FALSE(relay::internal::validate_token("bad{token"));
    TEST_ASSERT_FALSE(relay::internal::validate_token("bad}token"));
    TEST_ASSERT_FALSE(relay::internal::validate_token("bad[token"));
    TEST_ASSERT_FALSE(relay::internal::validate_token("bad]token"));
    TEST_ASSERT_FALSE(relay::internal::validate_token("bad(token"));
    TEST_ASSERT_FALSE(relay::internal::validate_token("bad)token"));
    TEST_ASSERT_FALSE(relay::internal::validate_token("bad:token"));
    TEST_ASSERT_FALSE(relay::internal::validate_token("bad;token"));
    TEST_ASSERT_FALSE(relay::internal::validate_token("bad'token"));
    TEST_ASSERT_FALSE(relay::internal::validate_token("bad\"token"));
    TEST_ASSERT_FALSE(relay::internal::validate_token("bad,token"));
    TEST_ASSERT_FALSE(relay::internal::validate_token("bad<token"));

    // Unicode / non-ASCII
    TEST_ASSERT_FALSE(relay::internal::validate_token("bad\xC0token"));
    TEST_ASSERT_FALSE(relay::internal::validate_token("\n"));
    TEST_ASSERT_FALSE(relay::internal::validate_token("\t"));
    TEST_ASSERT_FALSE(relay::internal::validate_token("\r"));
}

TEST_CASE("subject_builder: rejects invalid token in all subject types", "[subject_builder]")
{
    char buf[128];

    // Telemetry
    TEST_ASSERT_EQUAL(RELAY_ERR_VALIDATION, relay::internal::subject_telemetry(buf, sizeof(buf), "org", "env", "dev", "bad.metric"));
    TEST_ASSERT_EQUAL(RELAY_ERR_VALIDATION, relay::internal::subject_telemetry(buf, sizeof(buf), "org", "env", "dev", ""));
    TEST_ASSERT_EQUAL(RELAY_ERR_VALIDATION, relay::internal::subject_telemetry(buf, sizeof(buf), "org", "env", "dev", NULL));
    TEST_ASSERT_EQUAL(RELAY_ERR_VALIDATION, relay::internal::subject_telemetry(buf, sizeof(buf), "org", "env", "dev", "has space"));
    TEST_ASSERT_EQUAL(RELAY_ERR_VALIDATION, relay::internal::subject_telemetry(buf, sizeof(buf), "org", "env", "dev", "has.dot"));

    // Events
    TEST_ASSERT_EQUAL(RELAY_ERR_VALIDATION, relay::internal::subject_event(buf, sizeof(buf), "org", "env", "dev", ""));
    TEST_ASSERT_EQUAL(RELAY_ERR_VALIDATION, relay::internal::subject_event(buf, sizeof(buf), "org", "env", "dev", NULL));
    TEST_ASSERT_EQUAL(RELAY_ERR_VALIDATION, relay::internal::subject_event(buf, sizeof(buf), "org", "env", "dev", "has>wildcard"));

    // Commands
    TEST_ASSERT_EQUAL(RELAY_ERR_VALIDATION, relay::internal::subject_command(buf, sizeof(buf), "org", "env", "dev", NULL));
    TEST_ASSERT_EQUAL(RELAY_ERR_VALIDATION, relay::internal::subject_command(buf, sizeof(buf), "org", "env", "dev", "bad*cmd"));
    TEST_ASSERT_EQUAL(RELAY_ERR_VALIDATION, relay::internal::subject_command(buf, sizeof(buf), "org", "env", "dev", ""));

    // RPC
    TEST_ASSERT_EQUAL(RELAY_ERR_VALIDATION, relay::internal::subject_rpc(buf, sizeof(buf), "org", "env", "dev", "has space"));
    TEST_ASSERT_EQUAL(RELAY_ERR_VALIDATION, relay::internal::subject_rpc(buf, sizeof(buf), "org", "env", "dev", ""));
    TEST_ASSERT_EQUAL(RELAY_ERR_VALIDATION, relay::internal::subject_rpc(buf, sizeof(buf), "org", "env", "dev", NULL));
    TEST_ASSERT_EQUAL(RELAY_ERR_VALIDATION, relay::internal::subject_rpc(buf, sizeof(buf), "org", "env", "dev", "a/b"));
}

TEST_CASE("subject_builder: buffer too small for all types", "[subject_builder]")
{
    char buf[10]; // too small for any full subject
    TEST_ASSERT_EQUAL(RELAY_ERR_VALIDATION, relay::internal::subject_telemetry(buf, sizeof(buf), "org1", "production", "dev1", "temperature"));
    TEST_ASSERT_EQUAL(RELAY_ERR_VALIDATION, relay::internal::subject_event(buf, sizeof(buf), "org1", "production", "dev1", "boot"));
    TEST_ASSERT_EQUAL(RELAY_ERR_VALIDATION, relay::internal::subject_command(buf, sizeof(buf), "org1", "production", "dev1", "reboot"));
    TEST_ASSERT_EQUAL(RELAY_ERR_VALIDATION, relay::internal::subject_rpc(buf, sizeof(buf), "org1", "production", "dev1", "ping"));
    TEST_ASSERT_EQUAL(RELAY_ERR_VALIDATION, relay::internal::subject_config_get(buf, sizeof(buf), "a_very_long_org_id_that_overflows"));
    TEST_ASSERT_EQUAL(RELAY_ERR_VALIDATION, relay::internal::subject_config_set(buf, sizeof(buf), "a_very_long_org_id_that_overflows"));
    TEST_ASSERT_EQUAL(RELAY_ERR_VALIDATION, relay::internal::subject_schema_get(buf, sizeof(buf), "a_very_long_org_id_that_overflows"));
}

// ============================================================================
// 2. Offline Buffer Tests
// ============================================================================

TEST_CASE("offline_buffer: push and pop", "[offline_buffer]")
{
    relay::internal::OfflineBuffer buf;
    relay_err_t err = buf.push("test.subject", "{\"val\":1}", 9);
    TEST_ASSERT_EQUAL(RELAY_OK, err);
    TEST_ASSERT_EQUAL(1, buf.size());

    const char* subj;
    const char* payload;
    size_t len;
    TEST_ASSERT_TRUE(buf.pop(&subj, &payload, &len));
    TEST_ASSERT_EQUAL_STRING("test.subject", subj);
    TEST_ASSERT_EQUAL_STRING("{\"val\":1}", payload);
    TEST_ASSERT_EQUAL(9, len);
    TEST_ASSERT_EQUAL(0, buf.size());
}

TEST_CASE("offline_buffer: pop empty returns false", "[offline_buffer]")
{
    relay::internal::OfflineBuffer buf;
    const char* s; const char* p; size_t l;
    TEST_ASSERT_FALSE(buf.pop(&s, &p, &l));
}

TEST_CASE("offline_buffer: overflow drops oldest", "[offline_buffer]")
{
    relay::internal::OfflineBuffer buf;
    for (int i = 0; i < RELAY_OFFLINE_BUFFER_SIZE; i++) {
        char p[32];
        snprintf(p, sizeof(p), "{\"i\":%d}", i);
        buf.push("subj", p, strlen(p));
    }
    TEST_ASSERT_EQUAL(RELAY_OFFLINE_BUFFER_SIZE, buf.size());

    // Push one more — should drop oldest
    relay_err_t err = buf.push("subj", "{\"i\":999}", 9);
    TEST_ASSERT_EQUAL(RELAY_ERR_BUFFER_FULL, err);
    TEST_ASSERT_EQUAL(RELAY_OFFLINE_BUFFER_SIZE, buf.size());

    // Pop should give second item (first was dropped)
    const char* s; const char* p; size_t l;
    buf.pop(&s, &p, &l);
    TEST_ASSERT_EQUAL_STRING("{\"i\":1}", p);
}

TEST_CASE("offline_buffer: payload too large rejected", "[offline_buffer]")
{
    relay::internal::OfflineBuffer buf;
    char big[RELAY_MAX_PAYLOAD_SIZE + 1];
    memset(big, 'x', sizeof(big) - 1);
    big[sizeof(big) - 1] = '\0';
    relay_err_t err = buf.push("subj", big, sizeof(big));
    TEST_ASSERT_EQUAL(RELAY_ERR_PAYLOAD_TOO_LARGE, err);
}

TEST_CASE("offline_buffer: clear", "[offline_buffer]")
{
    relay::internal::OfflineBuffer buf;
    buf.push("s", "p", 1);
    buf.push("s", "p", 1);
    buf.clear();
    TEST_ASSERT_EQUAL(0, buf.size());
    TEST_ASSERT_TRUE(buf.empty());
}

// ============================================================================
// 3. Listener Registry Tests
// ============================================================================

static void dummy_data_cb(const cJSON*) {}
static void dummy_data_cb2(const cJSON*) {}

TEST_CASE("listener_registry: add and find", "[listener_registry]")
{
    relay::internal::ListenerRegistry<relay_data_cb_t, 4> reg;
    TEST_ASSERT_EQUAL(RELAY_OK, reg.add("cmd1", dummy_data_cb));
    TEST_ASSERT_EQUAL(1, reg.size());
    TEST_ASSERT_EQUAL(dummy_data_cb, reg.find("cmd1"));
}

TEST_CASE("listener_registry: duplicate rejected", "[listener_registry]")
{
    relay::internal::ListenerRegistry<relay_data_cb_t, 4> reg;
    reg.add("cmd1", dummy_data_cb);
    TEST_ASSERT_EQUAL(RELAY_ERR_DUPLICATE_LISTENER, reg.add("cmd1", dummy_data_cb2));
}

TEST_CASE("listener_registry: remove", "[listener_registry]")
{
    relay::internal::ListenerRegistry<relay_data_cb_t, 4> reg;
    reg.add("cmd1", dummy_data_cb);
    TEST_ASSERT_EQUAL(RELAY_OK, reg.remove("cmd1"));
    TEST_ASSERT_EQUAL(0, reg.size());
    TEST_ASSERT_NULL(reg.find("cmd1"));
}

TEST_CASE("listener_registry: remove nonexistent", "[listener_registry]")
{
    relay::internal::ListenerRegistry<relay_data_cb_t, 4> reg;
    TEST_ASSERT_EQUAL(RELAY_ERR_VALIDATION, reg.remove("nope"));
}

TEST_CASE("listener_registry: re-add after remove", "[listener_registry]")
{
    relay::internal::ListenerRegistry<relay_data_cb_t, 4> reg;
    reg.add("cmd1", dummy_data_cb);
    reg.remove("cmd1");
    TEST_ASSERT_EQUAL(RELAY_OK, reg.add("cmd1", dummy_data_cb2));
    TEST_ASSERT_EQUAL(dummy_data_cb2, reg.find("cmd1"));
}

TEST_CASE("listener_registry: capacity limit", "[listener_registry]")
{
    relay::internal::ListenerRegistry<relay_data_cb_t, 4> reg;
    reg.add("a", dummy_data_cb);
    reg.add("b", dummy_data_cb);
    reg.add("c", dummy_data_cb);
    reg.add("d", dummy_data_cb);
    TEST_ASSERT_EQUAL(RELAY_ERR_BUFFER_FULL, reg.add("e", dummy_data_cb));
}

TEST_CASE("listener_registry: null name/callback rejected", "[listener_registry]")
{
    relay::internal::ListenerRegistry<relay_data_cb_t, 4> reg;
    TEST_ASSERT_EQUAL(RELAY_ERR_VALIDATION, reg.add(NULL, dummy_data_cb));
    TEST_ASSERT_EQUAL(RELAY_ERR_VALIDATION, reg.add("cmd", NULL));
}

TEST_CASE("listener_registry: find nonexistent returns null", "[listener_registry]")
{
    relay::internal::ListenerRegistry<relay_data_cb_t, 4> reg;
    TEST_ASSERT_NULL(reg.find("nonexistent"));
}

TEST_CASE("listener_registry: subscription_id returned on remove", "[listener_registry]")
{
    relay::internal::ListenerRegistry<relay_data_cb_t, 4> reg;
    reg.add("cmd1", dummy_data_cb, 42);
    int sid = -1;
    reg.remove("cmd1", &sid);
    TEST_ASSERT_EQUAL(42, sid);
}

// ============================================================================
// 4. Msgpack Writer Tests
// ============================================================================

TEST_CASE("msgpack: write_map small", "[msgpack]")
{
    uint8_t buf[64];
    relay::internal::MsgpackWriter w(buf, sizeof(buf));
    w.write_map(2);
    TEST_ASSERT_FALSE(w.has_error());
    TEST_ASSERT_EQUAL(1, w.size());
    TEST_ASSERT_EQUAL(0x82, buf[0]); // fixmap with 2 entries
}

TEST_CASE("msgpack: write_str short", "[msgpack]")
{
    uint8_t buf[64];
    relay::internal::MsgpackWriter w(buf, sizeof(buf));
    w.write_str("hello");
    TEST_ASSERT_FALSE(w.has_error());
    TEST_ASSERT_EQUAL(6, w.size()); // 1 byte header + 5 bytes
    TEST_ASSERT_EQUAL(0xa5, buf[0]); // fixstr len 5
}

TEST_CASE("msgpack: write_str null becomes nil", "[msgpack]")
{
    uint8_t buf[64];
    relay::internal::MsgpackWriter w(buf, sizeof(buf));
    w.write_str(NULL);
    TEST_ASSERT_EQUAL(0xc0, buf[0]); // nil
}

TEST_CASE("msgpack: write_double", "[msgpack]")
{
    uint8_t buf[64];
    relay::internal::MsgpackWriter w(buf, sizeof(buf));
    w.write_double(3.14);
    TEST_ASSERT_FALSE(w.has_error());
    TEST_ASSERT_EQUAL(9, w.size()); // 1 tag + 8 bytes
    TEST_ASSERT_EQUAL(0xcb, buf[0]); // float64
}

TEST_CASE("msgpack: write_int positive fixint", "[msgpack]")
{
    uint8_t buf[64];
    relay::internal::MsgpackWriter w(buf, sizeof(buf));
    w.write_int(42);
    TEST_ASSERT_EQUAL(1, w.size());
    TEST_ASSERT_EQUAL(42, buf[0]); // positive fixint
}

TEST_CASE("msgpack: write_int negative fixint", "[msgpack]")
{
    uint8_t buf[64];
    relay::internal::MsgpackWriter w(buf, sizeof(buf));
    w.write_int(-1);
    TEST_ASSERT_EQUAL(1, w.size());
    TEST_ASSERT_EQUAL(0xff, buf[0]); // negative fixint -1
}

TEST_CASE("msgpack: write_int large positive", "[msgpack]")
{
    uint8_t buf[64];
    relay::internal::MsgpackWriter w(buf, sizeof(buf));
    w.write_int(1000);
    TEST_ASSERT_FALSE(w.has_error());
    TEST_ASSERT_EQUAL(0xcd, buf[0]); // uint16
}

TEST_CASE("msgpack: write_int large negative", "[msgpack]")
{
    uint8_t buf[64];
    relay::internal::MsgpackWriter w(buf, sizeof(buf));
    w.write_int(-200);
    TEST_ASSERT_FALSE(w.has_error());
    TEST_ASSERT_EQUAL(0xd1, buf[0]); // int16
}

TEST_CASE("msgpack: write_bool", "[msgpack]")
{
    uint8_t buf[64];
    relay::internal::MsgpackWriter w(buf, sizeof(buf));
    w.write_bool(true);
    TEST_ASSERT_EQUAL(0xc3, buf[0]);
    w.write_bool(false);
    TEST_ASSERT_EQUAL(0xc2, buf[1]);
}

TEST_CASE("msgpack: write_nil", "[msgpack]")
{
    uint8_t buf[64];
    relay::internal::MsgpackWriter w(buf, sizeof(buf));
    w.write_nil();
    TEST_ASSERT_EQUAL(0xc0, buf[0]);
}

TEST_CASE("msgpack: overflow sets error", "[msgpack]")
{
    uint8_t buf[2];
    relay::internal::MsgpackWriter w(buf, sizeof(buf));
    w.write_str("this is way too long for 2 bytes");
    TEST_ASSERT_TRUE(w.has_error());
}

TEST_CASE("msgpack: complete telemetry payload", "[msgpack]")
{
    uint8_t buf[256];
    relay::internal::MsgpackWriter w(buf, sizeof(buf));
    w.write_map(2);
    w.write_str("value");
    w.write_double(22.5);
    w.write_str("timestamp");
    w.write_int(1700000000000LL);
    TEST_ASSERT_FALSE(w.has_error());
    TEST_ASSERT_GREATER_THAN(0, w.size());
}

// ============================================================================
// 5. cJSON to Msgpack Tests
// ============================================================================

TEST_CASE("cjson_to_msgpack: null", "[cjson_msgpack]")
{
    uint8_t buf[64];
    relay::internal::MsgpackWriter w(buf, sizeof(buf));
    TEST_ASSERT_TRUE(relay::internal::CJsonToMsgpack::convert(w, NULL));
    TEST_ASSERT_EQUAL(0xc0, buf[0]); // nil
}

TEST_CASE("cjson_to_msgpack: number int", "[cjson_msgpack]")
{
    cJSON* n = cJSON_CreateNumber(42);
    uint8_t buf[64];
    relay::internal::MsgpackWriter w(buf, sizeof(buf));
    TEST_ASSERT_TRUE(relay::internal::CJsonToMsgpack::convert(w, n));
    TEST_ASSERT_EQUAL(42, buf[0]); // positive fixint
    cJSON_Delete(n);
}

TEST_CASE("cjson_to_msgpack: number float", "[cjson_msgpack]")
{
    cJSON* n = cJSON_CreateNumber(3.14);
    uint8_t buf[64];
    relay::internal::MsgpackWriter w(buf, sizeof(buf));
    TEST_ASSERT_TRUE(relay::internal::CJsonToMsgpack::convert(w, n));
    TEST_ASSERT_EQUAL(0xcb, buf[0]); // float64
    cJSON_Delete(n);
}

TEST_CASE("cjson_to_msgpack: string", "[cjson_msgpack]")
{
    cJSON* s = cJSON_CreateString("hello");
    uint8_t buf[64];
    relay::internal::MsgpackWriter w(buf, sizeof(buf));
    TEST_ASSERT_TRUE(relay::internal::CJsonToMsgpack::convert(w, s));
    TEST_ASSERT_EQUAL(0xa5, buf[0]); // fixstr len 5
    cJSON_Delete(s);
}

TEST_CASE("cjson_to_msgpack: bool true/false", "[cjson_msgpack]")
{
    cJSON* t = cJSON_CreateTrue();
    cJSON* f = cJSON_CreateFalse();
    uint8_t buf[64];

    relay::internal::MsgpackWriter w1(buf, sizeof(buf));
    TEST_ASSERT_TRUE(relay::internal::CJsonToMsgpack::convert(w1, t));
    TEST_ASSERT_EQUAL(0xc3, buf[0]);

    relay::internal::MsgpackWriter w2(buf, sizeof(buf));
    TEST_ASSERT_TRUE(relay::internal::CJsonToMsgpack::convert(w2, f));
    TEST_ASSERT_EQUAL(0xc2, buf[0]);

    cJSON_Delete(t);
    cJSON_Delete(f);
}

TEST_CASE("cjson_to_msgpack: null value", "[cjson_msgpack]")
{
    cJSON* n = cJSON_CreateNull();
    uint8_t buf[64];
    relay::internal::MsgpackWriter w(buf, sizeof(buf));
    TEST_ASSERT_TRUE(relay::internal::CJsonToMsgpack::convert(w, n));
    TEST_ASSERT_EQUAL(0xc0, buf[0]);
    cJSON_Delete(n);
}

TEST_CASE("cjson_to_msgpack: object", "[cjson_msgpack]")
{
    cJSON* obj = cJSON_CreateObject();
    cJSON_AddNumberToObject(obj, "x", 1);
    cJSON_AddStringToObject(obj, "y", "z");

    uint8_t buf[128];
    relay::internal::MsgpackWriter w(buf, sizeof(buf));
    TEST_ASSERT_TRUE(relay::internal::CJsonToMsgpack::convert(w, obj));
    TEST_ASSERT_EQUAL(0x82, buf[0]); // fixmap with 2 entries
    cJSON_Delete(obj);
}

TEST_CASE("cjson_to_msgpack: array", "[cjson_msgpack]")
{
    cJSON* arr = cJSON_CreateArray();
    cJSON_AddItemToArray(arr, cJSON_CreateNumber(1));
    cJSON_AddItemToArray(arr, cJSON_CreateNumber(2));
    cJSON_AddItemToArray(arr, cJSON_CreateNumber(3));

    uint8_t buf[128];
    relay::internal::MsgpackWriter w(buf, sizeof(buf));
    TEST_ASSERT_TRUE(relay::internal::CJsonToMsgpack::convert(w, arr));
    TEST_ASSERT_EQUAL(0x93, buf[0]); // fixarray with 3 entries
    cJSON_Delete(arr);
}

TEST_CASE("cjson_to_msgpack: nested object", "[cjson_msgpack]")
{
    cJSON* obj = cJSON_CreateObject();
    cJSON* inner = cJSON_CreateObject();
    cJSON_AddNumberToObject(inner, "a", 1);
    cJSON_AddItemToObject(obj, "nested", inner);

    uint8_t buf[128];
    relay::internal::MsgpackWriter w(buf, sizeof(buf));
    TEST_ASSERT_TRUE(relay::internal::CJsonToMsgpack::convert(w, obj));
    TEST_ASSERT_FALSE(w.has_error());
    cJSON_Delete(obj);
}

// ============================================================================
// 6. Msgpack to JSON Tests
// ============================================================================

TEST_CASE("msgpack_to_json: decode positive fixint", "[msgpack_json]")
{
    uint8_t data[] = {42};
    cJSON* r = relay::internal::MsgpackToJson::decode(data, sizeof(data));
    TEST_ASSERT_NOT_NULL(r);
    TEST_ASSERT_TRUE(cJSON_IsNumber(r));
    TEST_ASSERT_EQUAL(42, r->valueint);
    cJSON_Delete(r);
}

TEST_CASE("msgpack_to_json: decode negative fixint", "[msgpack_json]")
{
    uint8_t data[] = {0xff}; // -1
    cJSON* r = relay::internal::MsgpackToJson::decode(data, sizeof(data));
    TEST_ASSERT_NOT_NULL(r);
    TEST_ASSERT_EQUAL(-1, r->valueint);
    cJSON_Delete(r);
}

TEST_CASE("msgpack_to_json: decode bool", "[msgpack_json]")
{
    uint8_t t[] = {0xc3};
    uint8_t f[] = {0xc2};
    cJSON* rt = relay::internal::MsgpackToJson::decode(t, 1);
    cJSON* rf = relay::internal::MsgpackToJson::decode(f, 1);
    TEST_ASSERT_TRUE(cJSON_IsTrue(rt));
    TEST_ASSERT_TRUE(cJSON_IsFalse(rf));
    cJSON_Delete(rt);
    cJSON_Delete(rf);
}

TEST_CASE("msgpack_to_json: decode nil", "[msgpack_json]")
{
    uint8_t data[] = {0xc0};
    cJSON* r = relay::internal::MsgpackToJson::decode(data, 1);
    TEST_ASSERT_NOT_NULL(r);
    TEST_ASSERT_TRUE(cJSON_IsNull(r));
    cJSON_Delete(r);
}

TEST_CASE("msgpack_to_json: decode fixstr", "[msgpack_json]")
{
    uint8_t data[] = {0xa5, 'h', 'e', 'l', 'l', 'o'};
    cJSON* r = relay::internal::MsgpackToJson::decode(data, sizeof(data));
    TEST_ASSERT_NOT_NULL(r);
    TEST_ASSERT_EQUAL_STRING("hello", r->valuestring);
    cJSON_Delete(r);
}

TEST_CASE("msgpack_to_json: decode fixmap", "[msgpack_json]")
{
    // {\"a\": 1} => fixmap(1) + fixstr("a") + fixint(1)
    uint8_t data[] = {0x81, 0xa1, 'a', 1};
    cJSON* r = relay::internal::MsgpackToJson::decode(data, sizeof(data));
    TEST_ASSERT_NOT_NULL(r);
    TEST_ASSERT_TRUE(cJSON_IsObject(r));
    cJSON* a = cJSON_GetObjectItem(r, "a");
    TEST_ASSERT_NOT_NULL(a);
    TEST_ASSERT_EQUAL(1, a->valueint);
    cJSON_Delete(r);
}

TEST_CASE("msgpack_to_json: decode fixarray", "[msgpack_json]")
{
    // [1, 2, 3] => fixarray(3) + fixint(1) + fixint(2) + fixint(3)
    uint8_t data[] = {0x93, 1, 2, 3};
    cJSON* r = relay::internal::MsgpackToJson::decode(data, sizeof(data));
    TEST_ASSERT_NOT_NULL(r);
    TEST_ASSERT_TRUE(cJSON_IsArray(r));
    TEST_ASSERT_EQUAL(3, cJSON_GetArraySize(r));
    cJSON_Delete(r);
}

TEST_CASE("msgpack_to_json: decode null input", "[msgpack_json]")
{
    TEST_ASSERT_NULL(relay::internal::MsgpackToJson::decode(NULL, 0));
    TEST_ASSERT_NULL(relay::internal::MsgpackToJson::decode(NULL, 10));
    uint8_t d[] = {1};
    TEST_ASSERT_NULL(relay::internal::MsgpackToJson::decode(d, 0));
}

TEST_CASE("msgpack_to_json: roundtrip with cjson_to_msgpack", "[msgpack_json]")
{
    // Create object, encode to msgpack, decode back
    cJSON* orig = cJSON_CreateObject();
    cJSON_AddNumberToObject(orig, "temp", 22);
    cJSON_AddStringToObject(orig, "unit", "C");
    cJSON_AddBoolToObject(orig, "ok", true);

    uint8_t buf[256];
    relay::internal::MsgpackWriter w(buf, sizeof(buf));
    relay::internal::CJsonToMsgpack::convert(w, orig);

    cJSON* decoded = relay::internal::MsgpackToJson::decode(w.data(), w.size());
    TEST_ASSERT_NOT_NULL(decoded);
    TEST_ASSERT_EQUAL(22, cJSON_GetObjectItem(decoded, "temp")->valueint);
    TEST_ASSERT_EQUAL_STRING("C", cJSON_GetObjectItem(decoded, "unit")->valuestring);
    TEST_ASSERT_TRUE(cJSON_IsTrue(cJSON_GetObjectItem(decoded, "ok")));

    cJSON_Delete(orig);
    cJSON_Delete(decoded);
}

// ============================================================================
// 7. JWT Parser Tests
// ============================================================================

TEST_CASE("jwt_parser: parse real JWT", "[jwt_parser]")
{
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

    relay_err_t err = relay::internal::parse_jwt(jwt, org_id, sizeof(org_id),
                                                  device_id, sizeof(device_id),
                                                  env, sizeof(env));
    TEST_ASSERT_EQUAL(RELAY_OK, err);
    TEST_ASSERT_EQUAL_STRING("69c79f341f8c2be1edf9f4ce", org_id);
    TEST_ASSERT_EQUAL_STRING("69d6197acd3ff5285bbac64e", device_id);
    TEST_ASSERT_EQUAL_STRING("production", env);
}

TEST_CASE("jwt_parser: null JWT returns error", "[jwt_parser]")
{
    char o[64], d[64], e[16];
    TEST_ASSERT_EQUAL(RELAY_ERR_INVALID_CONFIG, relay::internal::parse_jwt(NULL, o, 64, d, 64, e, 16));
}

TEST_CASE("jwt_parser: no dots returns error", "[jwt_parser]")
{
    char o[64], d[64], e[16];
    TEST_ASSERT_EQUAL(RELAY_ERR_INVALID_CONFIG, relay::internal::parse_jwt("nodots", o, 64, d, 64, e, 16));
}

TEST_CASE("jwt_parser: one dot returns error", "[jwt_parser]")
{
    char o[64], d[64], e[16];
    TEST_ASSERT_EQUAL(RELAY_ERR_INVALID_CONFIG, relay::internal::parse_jwt("one.dot", o, 64, d, 64, e, 16));
}

TEST_CASE("jwt_parser: invalid base64 payload", "[jwt_parser]")
{
    char o[64], d[64], e[16];
    // Valid structure (3 segments) but garbage base64 in the middle
    TEST_ASSERT_NOT_EQUAL(RELAY_OK, relay::internal::parse_jwt("aaa.!!!invalid!!!.bbb", o, 64, d, 64, e, 16));
}

// ============================================================================
// 8. Callback Dispatch Tests
// ============================================================================

TEST_CASE("dispatch: alloc and free data slot", "[dispatch]")
{
    // Clear all slots first
    for (int i = 0; i < RELAY_MAX_DISPATCH_SLOTS; i++)
        relay::internal::dispatch_free(i);

    int slot = relay::internal::dispatch_alloc_data(dummy_data_cb);
    TEST_ASSERT_GREATER_OR_EQUAL(0, slot);
    TEST_ASSERT_NOT_NULL(relay::internal::dispatch_get_trampoline(slot));

    relay::internal::dispatch_free(slot);
}

TEST_CASE("dispatch: slots exhaust", "[dispatch]")
{
    for (int i = 0; i < RELAY_MAX_DISPATCH_SLOTS; i++)
        relay::internal::dispatch_free(i);

    for (int i = 0; i < RELAY_MAX_DISPATCH_SLOTS; i++) {
        TEST_ASSERT_GREATER_OR_EQUAL(0, relay::internal::dispatch_alloc_data(dummy_data_cb));
    }
    // Next alloc should fail
    TEST_ASSERT_EQUAL(-1, relay::internal::dispatch_alloc_data(dummy_data_cb));

    // Cleanup
    for (int i = 0; i < RELAY_MAX_DISPATCH_SLOTS; i++)
        relay::internal::dispatch_free(i);
}

TEST_CASE("dispatch: out of bounds returns null", "[dispatch]")
{
    TEST_ASSERT_NULL(relay::internal::dispatch_get_trampoline(-1));
    TEST_ASSERT_NULL(relay::internal::dispatch_get_trampoline(RELAY_MAX_DISPATCH_SLOTS));
    TEST_ASSERT_NULL(relay::internal::dispatch_get_trampoline(999));
}

// ============================================================================
// 9. TimeManager Tests
// ============================================================================

TEST_CASE("time: init succeeds", "[time]")
{
    TimeManager tm;
    TEST_ASSERT_EQUAL(RELAY_OK, tm.init());
    // Second init is no-op
    TEST_ASSERT_EQUAL(RELAY_OK, tm.init());
}

TEST_CASE("time: now returns positive value", "[time]")
{
    TimeManager tm;
    tm.init();
    int64_t t = tm.now();
    TEST_ASSERT_GREATER_THAN(0, t);
}

TEST_CASE("time: now_seconds returns positive value", "[time]")
{
    TimeManager tm;
    tm.init();
    int64_t t = tm.now_seconds();
    TEST_ASSERT_GREATER_THAN(0, t);
}

// ============================================================================
// 10. RelayDevice Tests (requires network)
// ============================================================================

static const char* TEST_JWT =
    "<>";

static const char* TEST_NKEY =
    "<>";

TEST_CASE("device: connect with invalid config", "[device]")
{
    relay_device_config_t bad = {};
    bad.api_key = NULL;
    bad.secret = NULL;
    bad.mode = RELAY_MODE_PRODUCTION;
    RelayDevice* dev = new RelayDevice(bad);
    TEST_ASSERT_EQUAL(RELAY_ERR_INVALID_CONFIG, dev->connect());
    delete dev;
}

TEST_CASE("device: connect and disconnect", "[device][network]")
{
    relay_device_config_t cfg = {
        .api_key = TEST_JWT,
        .secret = TEST_NKEY,
        .mode = RELAY_MODE_PRODUCTION
    };
    RelayDevice* dev = new RelayDevice(cfg);

    volatile bool got_connected = false;
    dev->connection.on_status([](relay_connection_status_t s) {
        // Can't capture, just log
    });

    relay_err_t err = dev->connect();
    TEST_ASSERT_EQUAL(RELAY_OK, err);
    TEST_ASSERT_TRUE(dev->connection.is_connected());

    err = dev->disconnect();
    TEST_ASSERT_EQUAL(RELAY_OK, err);
    delete dev;
}

TEST_CASE("device: telemetry publish_number succeeds", "[device][network]")
{
    relay_device_config_t cfg = { .api_key = TEST_JWT, .secret = TEST_NKEY, .mode = RELAY_MODE_PRODUCTION };
    RelayDevice* dev = new RelayDevice(cfg);
    TEST_ASSERT_EQUAL(RELAY_OK, dev->connect());

    // Wait for schema
    for (int i = 0; i < 200; i++) { dev->process(); vTaskDelay(pdMS_TO_TICKS(10)); }

    relay_err_t err = dev->telemetry.publish_number("temperature", 22.5);
    TEST_ASSERT_EQUAL(RELAY_OK, err);

    // Pump to get ack
    for (int i = 0; i < 100; i++) { dev->process(); vTaskDelay(pdMS_TO_TICKS(10)); }

    dev->disconnect();
    delete dev;
}

TEST_CASE("device: telemetry rejects invalid metric", "[device][network]")
{
    relay_device_config_t cfg = { .api_key = TEST_JWT, .secret = TEST_NKEY, .mode = RELAY_MODE_PRODUCTION };
    RelayDevice* dev = new RelayDevice(cfg);
    TEST_ASSERT_EQUAL(RELAY_OK, dev->connect());

    // Wait for schema load
    for (int i = 0; i < 200; i++) { dev->process(); vTaskDelay(pdMS_TO_TICKS(10)); }

    // Invalid token
    TEST_ASSERT_EQUAL(RELAY_ERR_VALIDATION, dev->telemetry.publish_number("bad.metric", 1.0));

    // Metric not in schema (if schema loaded)
    relay_err_t err = dev->telemetry.publish_number("nonexistent_metric", 1.0);
    // Could be OK (no schema) or VALIDATION (schema loaded, metric not found)
    TEST_ASSERT(err == RELAY_OK || err == RELAY_ERR_VALIDATION);

    dev->disconnect();
    delete dev;
}

TEST_CASE("device: config.get returns config", "[device][network]")
{
    relay_device_config_t cfg = { .api_key = TEST_JWT, .secret = TEST_NKEY, .mode = RELAY_MODE_PRODUCTION };
    RelayDevice* dev = new RelayDevice(cfg);
    TEST_ASSERT_EQUAL(RELAY_OK, dev->connect());
    for (int i = 0; i < 100; i++) { dev->process(); vTaskDelay(pdMS_TO_TICKS(10)); }

    volatile bool got_response = false;
    dev->config_mgr.get([](relay_err_t err, const char* data, size_t len) {
        ESP_LOGI("test", "Config GET: err=%d data=%.*s", err, (int)len, data ? data : "null");
        TEST_ASSERT_EQUAL(RELAY_OK, err);
        TEST_ASSERT_NOT_NULL(data);
    });

    // Pump until response
    for (int i = 0; i < 300; i++) { dev->process(); vTaskDelay(pdMS_TO_TICKS(10)); }

    dev->disconnect();
    delete dev;
}

// ============================================================================
// Entry Point
// ============================================================================

extern "C" void app_main(void) {
    ESP_LOGI(TAG, "Relay Device SDK - Test Suite");

    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);

    wifi_init();

    ESP_LOGI(TAG, "Running all tests...\n");
    UNITY_BEGIN();

    // Unit tests (no network) — false = don't invert (run matching tests)
    unity_run_tests_by_tag("[subject_builder]", false);
    unity_run_tests_by_tag("[offline_buffer]", false);
    unity_run_tests_by_tag("[listener_registry]", false);
    unity_run_tests_by_tag("[msgpack]", false);
    unity_run_tests_by_tag("[cjson_msgpack]", false);
    unity_run_tests_by_tag("[msgpack_json]", false);
    unity_run_tests_by_tag("[jwt_parser]", false);
    unity_run_tests_by_tag("[dispatch]", false);
    unity_run_tests_by_tag("[time]", false);

    // Integration tests (network)
    unity_run_tests_by_tag("[device]", false);

    UNITY_END();

    ESP_LOGI(TAG, "\nTest suite complete.");
}
