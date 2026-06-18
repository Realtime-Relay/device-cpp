cmake_minimum_required(VERSION 3.10)

# Check if esp_websocket_client component is available
idf_build_get_property(build_components BUILD_COMPONENTS)
set(WEBSOCKET_AVAILABLE FALSE)
set(OPTIONAL_REQUIRES "")

if("esp_websocket_client" IN_LIST build_components)
    set(WEBSOCKET_AVAILABLE TRUE)
    set(OPTIONAL_REQUIRES esp_websocket_client)
elseif("espressif__esp_websocket_client" IN_LIST build_components)
    set(WEBSOCKET_AVAILABLE TRUE)
    set(OPTIONAL_REQUIRES espressif__esp_websocket_client)
endif()

if(NOT WEBSOCKET_AVAILABLE AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../managed_components/espressif__esp_websocket_client")
    set(WEBSOCKET_AVAILABLE TRUE)
    set(OPTIONAL_REQUIRES espressif__esp_websocket_client)
endif()

idf_component_register(
    SRCS "src/cJSON.c"
    INCLUDE_DIRS include
    # OTA deps (app_update/esp_http_client/nvs_flash/esp_app_format) are always
    # listed so relay/ota.h resolves; the code is compiled only when the
    # consumer sets -DRELAY_ENABLE_OTA=1 (the headers are #if-guarded).
    REQUIRES esp-tls mbedtls lwip app_update esp_http_client nvs_flash esp_app_format ${OPTIONAL_REQUIRES}
)

if(WEBSOCKET_AVAILABLE)
    target_compile_definitions(${COMPONENT_LIB} INTERFACE CONFIG_ESP_WEBSOCKET_CLIENT_ENABLE=1)
    message(STATUS "device-cpp: WebSocket support ENABLED")
else()
    message(STATUS "device-cpp: WebSocket support DISABLED")
endif()
