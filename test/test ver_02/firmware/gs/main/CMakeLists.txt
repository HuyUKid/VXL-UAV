set(GS_MAIN "${CMAKE_CURRENT_LIST_DIR}/../../../../../ground_station/main")
idf_component_register(
    SRCS "ground_station.c" "gs_benchmark.c" "${GS_MAIN}/gs_link.c" "${GS_MAIN}/gs_session.c"
    INCLUDE_DIRS "${GS_MAIN}"
    PRIV_REQUIRES secure_proto nvs_flash esp_event esp_hw_support esp_netif esp_wifi esp_timer heap
)

if(TEST02_MODE STREQUAL "distance")
    # Zero leaves the physical distance to the host running a series of measurements.
    if(NOT GS_DISTANCE_CM MATCHES "^(0|[1-9][0-9]*)$" OR GS_DISTANCE_CM GREATER 10000)
        message(FATAL_ERROR "GS_DISTANCE_CM must be an integer from 0 to 10000")
    endif()
    target_compile_definitions(${COMPONENT_LIB} PRIVATE GS_DISTANCE_CM=${GS_DISTANCE_CM})
elseif(TEST02_MODE STREQUAL "sweep")
    target_compile_definitions(${COMPONENT_LIB} PRIVATE TEST02_SWEEP)
elseif(TEST02_MODE STREQUAL "ram")
    target_include_directories(${COMPONENT_LIB} PRIVATE "${CMAKE_CURRENT_LIST_DIR}/../../..")
    target_compile_definitions(${COMPONENT_LIB} PRIVATE UAV_RAM_PROFILE)
else()
    message(FATAL_ERROR "Set TEST02_MODE to distance, sweep or ram")
endif()
