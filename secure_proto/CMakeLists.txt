idf_component_register(
    SRCS "proto_frame.c" "proto_crypto.c"
    INCLUDE_DIRS "."
    PRIV_REQUIRES mbedtls esp_timer
)

