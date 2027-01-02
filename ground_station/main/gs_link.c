#include "gs_link.h"

#include "esp_now.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include <string.h>

typedef struct {
    uint32_t seq;
    int64_t rx_us;
} echo_t;

typedef struct {
    int64_t completed_us;
    esp_now_send_status_t status;
} tx_event_t;

static QueueHandle_t tx_queue;
static QueueHandle_t echo_queue;
static uint8_t expected_peer[ESP_NOW_ETH_ALEN];

static TickType_t ticks_remaining(TickType_t start, TickType_t budget)
{
    const TickType_t elapsed = xTaskGetTickCount() - start;
    return elapsed < budget ? budget - elapsed : 0;
}

static void on_sent(const uint8_t *mac, esp_now_send_status_t status)
{
    if (mac == NULL || memcmp(mac, expected_peer, sizeof(expected_peer)) != 0) {
        return;
    }

    const tx_event_t event = {
        .completed_us = esp_timer_get_time(),
        .status = status,
    };
    xQueueSend(tx_queue, &event, 0);
}

static void on_echo(const esp_now_recv_info_t *info, const uint8_t *data, int len)
{
    int64_t rx_us = esp_timer_get_time();
    if (len != 4 || info == NULL || info->src_addr == NULL ||
        memcmp(info->src_addr, expected_peer, sizeof(expected_peer)) != 0) {
        return;
    }
    const echo_t echo = {
        .seq = (uint32_t)data[0] | ((uint32_t)data[1] << 8) |
               ((uint32_t)data[2] << 16) | ((uint32_t)data[3] << 24),
        .rx_us = rx_us,
    };
    xQueueSend(echo_queue, &echo, 0);
}

void gs_link_init(const uint8_t *peer_mac)
{
    memcpy(expected_peer, peer_mac, sizeof(expected_peer));

    echo_queue = xQueueCreate(8, sizeof(echo_t));
    tx_queue = xQueueCreate(1, sizeof(tx_event_t));
    configASSERT(echo_queue != NULL && tx_queue != NULL);

    ESP_ERROR_CHECK(esp_now_register_recv_cb(on_echo));
    ESP_ERROR_CHECK(esp_now_register_send_cb(on_sent));
}

echo_result_t send_frame_and_wait_echo(const uint8_t *peer_mac,
                                     const uint8_t *frame,
                                     size_t frame_len,
                                     uint32_t expected_seq)
{
    enum { RESPONSE_WINDOW_MS = 100 };
    const TickType_t budget = pdMS_TO_TICKS(RESPONSE_WINDOW_MS);
    xQueueReset(echo_queue);

    const TickType_t start_tick = xTaskGetTickCount();
    const int64_t tx_us = esp_timer_get_time();
    const esp_err_t error = esp_now_send(peer_mac, frame, frame_len);

    echo_result_t result = {
        .status = ECHO_SEND_FAILED,
        .send_error = error,
        .tx_call_us = esp_timer_get_time() - tx_us,
        .tx_cb_us = -1,
        .rtt_us = -1,
    };
    if (error != ESP_OK) {
        return result;
    }

    tx_event_t event;
    if (xQueueReceive(tx_queue, &event, ticks_remaining(start_tick, budget)) != pdTRUE) {
        result.status = ECHO_TX_CB_TIMEOUT;
        return result;
    }

    result.tx_cb_us = event.completed_us - tx_us;
    result.mac_ack = event.status == ESP_NOW_SEND_SUCCESS;
    result.status = ECHO_TIMEOUT;

    do {
        echo_t echo;
        if (xQueueReceive(echo_queue, &echo, ticks_remaining(start_tick, budget)) != pdTRUE) {
            break;
        }

        const int64_t rtt_us = echo.rx_us - tx_us;
        if (rtt_us < 0 || rtt_us > RESPONSE_WINDOW_MS * 1000LL) {
            continue;
        }
        if (echo.seq != expected_seq) {
            result.status = ECHO_MISMATCH;
            result.received_seq = echo.seq;
            continue;
        }

        result.status = ECHO_OK;
        result.rtt_us = rtt_us;
        return result;
    } while (ticks_remaining(start_tick, budget) > 0);
    return result;
}
