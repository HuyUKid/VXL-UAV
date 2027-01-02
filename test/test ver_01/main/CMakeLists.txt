set(gs ../firmware/ground_station/main)
set(srcs "test_${TEST8_CASE}.c")

if(TEST8_CASE STREQUAL "1")
    list(APPEND srcs "${gs}/ground_station.c" "${gs}/gs_session.c")
elseif(TEST8_CASE STREQUAL "2")
    list(APPEND srcs "${gs}/gs_session.c")
endif()

idf_component_register(
    SRCS ${srcs}
    INCLUDE_DIRS "." "${gs}"
    PRIV_REQUIRES secure_proto esp_timer esp_system nvs_flash esp_event esp_hw_support esp_netif esp_wifi
)
