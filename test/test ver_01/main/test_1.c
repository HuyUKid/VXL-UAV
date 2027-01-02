#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include "esp_now.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "gs_benchmark.h"
#include "gs_link.h"
#include "proto_frame.h"

enum { PACKETS_PER_SIZE = 50, PACKET_COUNT = 200, PERIOD_MS = 100 };

typedef struct {
    uint32_t session, seq;
    int64_t received_us;
    uint8_t status;
} measurement_echo_t;

static QueueHandle_t echo_queue;
static uint8_t expected_peer[ESP_NOW_ETH_ALEN];
static int64_t sent_at[PACKET_COUNT];
static int64_t rtt[PACKET_COUNT];

static void on_echo(const esp_now_recv_info_t *info, const uint8_t *data, int len)
{
    int64_t received_us = esp_timer_get_time();
    if (len != TEST_ECHO_SIZE || data[0] != 0xBB || data[1] != 0x66 ||
        memcmp(info->src_addr, expected_peer, sizeof(expected_peer)) != 0) {
        return;
    }
    const measurement_echo_t echo = {
        .session = read_u32(data + 4),
        .seq = read_u32(data + 8),
        .received_us = received_us,
        .status = data[2],
    };
    xQueueSend(echo_queue, &echo, 0);
}

void gs_link_init(const uint8_t *peer)
{
    memcpy(expected_peer, peer, sizeof(expected_peer));
    echo_queue = xQueueCreate(32, sizeof(measurement_echo_t));
    configASSERT(echo_queue);
    ESP_ERROR_CHECK(esp_now_register_recv_cb(on_echo));
}

static void collect_echoes(uint32_t session)
{
    measurement_echo_t echo;
    while (xQueueReceive(echo_queue, &echo, 0) == pdTRUE) {
        if (echo.session != session || echo.seq == 0 || echo.seq > PACKET_COUNT ||
            echo.status != FRAME_OK) {
            continue;
        }
        size_t index = echo.seq - 1;
        if (sent_at[index] != 0 && rtt[index] == -1 && echo.received_us >= sent_at[index]) {
            rtt[index] = echo.received_us - sent_at[index];
        }
    }
}

void gs_benchmark_run(const uint8_t *peer, uint32_t session,
                      const uint8_t key[PROTO_CRYPTO_KEY_SIZE])
{
    static const size_t sizes[] = {16, 32, 64, 128};
    static esp_err_t send_errors[PACKET_COUNT];
    static frame_status_t pack_statuses[PACKET_COUNT];
    uint8_t payload[128], frame[PROTO_FRAME_MAX];
    _Static_assert(PROTO_OVERHEAD == 29, "Unexpected protocol overhead");

    for (size_t i = 0; i < PACKET_COUNT; ++i) {
        rtt[i] = -1;
    }
    printf("TEST_START,%" PRIu32 ",%d\n", session, PACKET_COUNT);
    TickType_t tick = xTaskGetTickCount();
    for (size_t i = 0; i < PACKET_COUNT; ++i) {
        size_t size = sizes[i / PACKETS_PER_SIZE];
        uint32_t seq = (uint32_t)i + 1;
        memset(payload, (uint8_t)seq, size);
        payload[0] = 1;
        pack_statuses[i] = build_frame(frame, sizeof(frame), session, seq, key, payload, size);
        if (pack_statuses[i] == FRAME_OK) {
            sent_at[i] = esp_timer_get_time();
            send_errors[i] = esp_now_send(peer, frame, size + PROTO_OVERHEAD);
            if (send_errors[i] != ESP_OK) {
                sent_at[i] = 0;
            }
        }
        // Echo wait and serial logging must not delay the next send.
        collect_echoes(session);
        vTaskDelayUntil(&tick, pdMS_TO_TICKS(PERIOD_MS));
    }
    for (unsigned i = 0; i < 5; ++i) {
        collect_echoes(session);
        vTaskDelay(pdMS_TO_TICKS(PERIOD_MS));
    }
    collect_echoes(session);

    for (size_t i = 0; i < PACKET_COUNT; ++i) {
        size_t size = sizes[i / PACKETS_PER_SIZE];
        printf("TEST8_TX,%" PRIu32 ",%zu,%zu,%zu,%d,%d,%" PRId64 ",%" PRId64 "\n",
               session, i + 1, size, size + PROTO_OVERHEAD, pack_statuses[i],
               (int)send_errors[i], sent_at[i], rtt[i]);
    }
    printf("TEST_DONE,%" PRIu32 ",%d\n", session, PACKET_COUNT);
}
