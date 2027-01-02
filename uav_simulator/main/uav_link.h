#pragma once

#include "esp_err.h"
#include "proto_frame.h"

typedef struct {
    int8_t rssi_dbm;
    size_t len;
    int64_t arrival_us;
    uint8_t bytes[PROTO_MAX_FRAME_SIZE];
} uav_packet_t;

void uav_link_init(void);
bool uav_link_receive(uav_packet_t *packet);
esp_err_t uav_link_send_echo(const uint8_t *peer_mac, uint32_t seq);
