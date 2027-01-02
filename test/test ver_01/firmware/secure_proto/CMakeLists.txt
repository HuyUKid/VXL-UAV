idf_component_register(
    SRCS "proto_frame.c" "proto_crypto.c" "test_metrics.c"
    INCLUDE_DIRS "."
    PRIV_REQUIRES mbedtls esp_timer esp_system heap freertos
)

