idf_component_register(
    SRCS "main.cpp"
    INCLUDE_DIRS "."
    # app_update: the OTA hook signatures reference esp_partition_t. The
    # heavier OTA deps (esp_http_client, app_update, nvs_flash) are pulled in
    # transitively by the device-cpp component's REQUIRES.
    # esp_driver_gpio: provides driver/gpio.h (the `driver` umbrella was split
    # per-peripheral in IDF 5.3+). Used by the XIAO C6 antenna init.
    REQUIRES device-cpp nvs_flash esp_wifi app_update esp_driver_gpio
)
