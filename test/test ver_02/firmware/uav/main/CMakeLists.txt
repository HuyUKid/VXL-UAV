set(UAV_MAIN "${CMAKE_CURRENT_LIST_DIR}/../../../../../uav_simulator/main")
idf_component_register(
    SRCS "uav_simulator.c" "${UAV_MAIN}/uav_link.c"
    INCLUDE_DIRS "${UAV_MAIN}"
    PRIV_REQUIRES secure_proto nvs_flash esp_event esp_hw_support esp_netif esp_wifi esp_timer heap
)

if(TEST02_MODE STREQUAL "ram")
    target_include_directories(${COMPONENT_LIB} PRIVATE "${CMAKE_CURRENT_LIST_DIR}/../../..")
    target_compile_definitions(${COMPONENT_LIB} PRIVATE UAV_RAM_PROFILE)
endif()
