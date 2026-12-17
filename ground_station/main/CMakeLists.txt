idf_component_register(
    SRCS "main.c" "payload_source.c" "gs_led.c"
    INCLUDE_DIRS "."
    REQUIRES secure_proto nvs_flash esp_wifi esp_netif esp_event esp_timer esp_driver_rmt
)
