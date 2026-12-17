idf_component_register(
    SRCS "proto_frame.c" "proto_crypto.c" "proto_bench_modes.c"
    INCLUDE_DIRS "include"
    REQUIRES mbedtls
)
