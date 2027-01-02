idf_component_register(
    SRCS
        "ground_station.c"
        "gs_link.c"
        "gs_session.c"
        "gs_benchmark.c"
    INCLUDE_DIRS "."
    PRIV_REQUIRES secure_proto nvs_flash esp_event esp_hw_support esp_netif esp_wifi esp_timer mbedtls
)
