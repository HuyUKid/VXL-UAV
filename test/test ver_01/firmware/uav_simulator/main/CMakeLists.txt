idf_component_register(
    SRCS "uav_simulator.c" "uav_link.c"
    INCLUDE_DIRS "."
    PRIV_REQUIRES secure_proto nvs_flash esp_event esp_hw_support esp_netif esp_wifi esp_timer
)


