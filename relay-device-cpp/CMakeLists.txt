cmake_minimum_required(VERSION 3.10)

idf_component_register(
    SRCS "src/cJSON.c"
    INCLUDE_DIRS include
    REQUIRES espidf-nats esp-tls mbedtls lwip
)
