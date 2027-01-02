#include "uav_link.h"
#include <string.h>
#include "esp_now.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

static QueueHandle_t packets;
static uint8_t expected_peer[ESP_NOW_ETH_ALEN];

static void on_packet(const esp_now_recv_info_t *info, const uint8_t *data, int len)
{
    int64_t arrival = esp_timer_get_time();
    if (len < PROTO_HEADER_SIZE || len > PROTO_FRAME_MAX ||
        memcmp(info->src_addr, expected_peer, sizeof(expected_peer)) != 0) {
        return;
    }
    uav_packet_t item = {.len = len, .rssi = info->rx_ctrl->rssi, .arrival = arrival};
    memcpy(item.bytes, data, len);
    xQueueSend(packets, &item, 0);
}

void uav_link_init(const uint8_t *peer)
{
    memcpy(expected_peer, peer, sizeof(expected_peer));
    packets = xQueueCreate(8, sizeof(uav_packet_t));
    configASSERT(packets);
    ESP_ERROR_CHECK(esp_now_register_recv_cb(on_packet));
}

bool uav_link_receive(uav_packet_t *packet)
{
    return xQueueReceive(packets, packet, portMAX_DELAY) == pdTRUE;
}

esp_err_t uav_link_send_echo(const uint8_t *peer, const uav_packet_t *packet,
                            uint32_t queued, uint32_t processed, frame_status_t status)
{
    uint8_t echo[TEST_ECHO_SIZE] = {0xBB, 0x66, (uint8_t)status, (uint8_t)packet->rssi};
    memcpy(echo + 4, packet->bytes + 2, 8);
    write_u32(echo + 12, queued);
    write_u32(echo + 16, processed);
    return esp_now_send(peer, echo, sizeof(echo));
}
