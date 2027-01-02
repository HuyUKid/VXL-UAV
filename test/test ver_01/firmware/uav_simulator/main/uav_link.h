#pragma once
#include "esp_err.h"
#include "proto_frame.h"

typedef struct {
    int len;
    int8_t rssi;
    int64_t arrival;
    uint8_t bytes[PROTO_FRAME_MAX];
} uav_packet_t;

void uav_link_init(const uint8_t *peer);
bool uav_link_receive(uav_packet_t *packet);
esp_err_t uav_link_send_echo(const uint8_t *peer, const uav_packet_t *packet,
                            uint32_t queued, uint32_t processed, frame_status_t status);
