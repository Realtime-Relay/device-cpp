cmake_minimum_required(VERSION 3.10)

# Check if esp_websocket_client component is available
# Managed components use namespace prefix (espressif__esp_websocket_client)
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

# Also check if the managed component directory exists (fallback detection)
if(NOT WEBSOCKET_AVAILABLE AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../managed_components/espressif__esp_websocket_client")
    set(WEBSOCKET_AVAILABLE TRUE)
    set(OPTIONAL_REQUIRES espressif__esp_websocket_client)
endif()

idf_component_register(
    INCLUDE_DIRS include
    REQUIRES esp-tls lwip mbedtls ${OPTIONAL_REQUIRES}
)

if(WEBSOCKET_AVAILABLE)
    target_compile_definitions(${COMPONENT_LIB} INTERFACE CONFIG_ESP_WEBSOCKET_CLIENT_ENABLE=1)
    message(STATUS "espidf-nats: WebSocket support ENABLED")
else()
    message(STATUS "espidf-nats: WebSocket support DISABLED")
endif()
