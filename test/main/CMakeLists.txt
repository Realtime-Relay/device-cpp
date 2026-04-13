idf_component_register(
    SRCS "main.cpp"
    INCLUDE_DIRS "."
    REQUIRES relay-device-cpp nvs_flash esp_wifi unity
)
