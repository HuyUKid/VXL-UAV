#include "uav_link.h"

#include "esp_now.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include <string.h>
#include "esp_timer.h"

static QueueHandle_t seq_queue;

static void on_receive(const esp_now_recv_info_t *info,
                       const uint8_t *data, int len)
{
    int64_t arrival_us = esp_timer_get_time();

    if (len <= PROTO_FRAME_OVERHEAD || len > PROTO_MAX_FRAME_SIZE) {
        return;
    }

    uav_packet_t packet = {
        .len = (size_t)len,
        .arrival_us = arrival_us,
        .rssi_dbm = (info && info->rx_ctrl) ? info->rx_ctrl->rssi : INT8_MIN,
    };
    memcpy(packet.bytes, data, packet.len);
    xQueueSend(seq_queue, &packet, 0);
}

void uav_link_init(void)
{
    seq_queue = xQueueCreate(8, sizeof(uav_packet_t));
    configASSERT(seq_queue != NULL);

    ESP_ERROR_CHECK(esp_now_register_recv_cb(on_receive));
}

bool uav_link_receive(uav_packet_t *packet)
{
    return xQueueReceive(seq_queue, packet, portMAX_DELAY) == pdTRUE;
}

esp_err_t uav_link_send_echo(const uint8_t *peer_mac, uint32_t seq)
{
    uint8_t reply[4] = {
        (uint8_t)seq,
        (uint8_t)(seq >> 8),
        (uint8_t)(seq >> 16),
        (uint8_t)(seq >> 24),
    };

    return esp_now_send(peer_mac, reply, sizeof(reply));
}
