#include "gs_benchmark.h"
#include <stdio.h>
#include <string.h>
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "gs_link.h"
#include "proto_frame.h"

void gs_benchmark_run(const uint8_t *peer_mac, uint32_t session_id,
                      const uint8_t key[PROTO_CRYPTO_KEY_SIZE])
{
    static const size_t sizes[] = {16, 32, 64, 128, 160, 192, 221, 222, 240};
    uint8_t frame[PROTO_FRAME_MAX], body[240];
    unsigned seq = 0;
    TickType_t tick = xTaskGetTickCount();
    const TickType_t period = pdMS_TO_TICKS(100);
    const int64_t start = esp_timer_get_time();
    printf("TEST_START,%lu,%d\n", (unsigned long)session_id, TEST_COUNT);
    for (unsigned i = 0; i < sizeof(sizes) / sizeof(sizes[0]); ++i) {
        size_t size = sizes[i];
        bool baseline = i < 4;
        unsigned count = baseline ? 50 : (size <= PROTO_PAYLOAD_MAX ? 10 : 5);
        for (unsigned sample = 0; sample < count; ++sample) {
            ++seq;
            int64_t t0 = esp_timer_get_time();
            memset(body, (uint8_t)seq, size);
            body[0] = 1;
            int64_t prepared = esp_timer_get_time();
            frame_status_t packed = build_frame(frame, sizeof(frame), session_id, seq, key, body, size);
            int64_t packed_at = esp_timer_get_time();
            size_t wire = size + PROTO_OVERHEAD;
            echo_result_t result = {
                .outcome = "pack_reject", .call_us = -1, .callback_us = -1, .rtt_us = -1,
                .after_callback_us = -1, .queue_us = -1, .processing_us = -1, .status = -1,
            };
            if (packed == FRAME_OK) {
                result = send_frame_and_wait_echo(peer_mac, frame, wire, session_id, seq);
            }
            int64_t serial_started = esp_timer_get_time();
            printf("TEST_PACKET,%lu,%u,%s,%zu,%zu,%s,%d,%d,%d,%lld,%lld,%lld,%lld,%lld,%lld,%ld,%ld,%d,%lld\n",
                   (unsigned long)session_id, seq, baseline ? "baseline" : "limit", size, wire,
                   result.outcome, packed, result.status, (int)result.send_error,
                   (long long)(prepared - t0), (long long)(packed_at - prepared),
                   (long long)result.call_us, (long long)result.callback_us, (long long)result.rtt_us,
                   (long long)result.after_callback_us, (long)result.queue_us, (long)result.processing_us,
                   result.rssi, (long long)(t0 - start));
            printf("TEST_SERIAL,%u,%lld\n", seq, (long long)(esp_timer_get_time() - serial_started));
            if (strcmp(result.outcome, "tx_callback_timeout") == 0) {
                puts("TEST_ABORT,tx_callback_timeout");
                return;
            }
            if ((TickType_t)(xTaskGetTickCount() - tick) > period) {
                tick = xTaskGetTickCount();
            }
            vTaskDelayUntil(&tick, period);
        }
    }
    test_metrics("GS", "after_packets");
    printf("TEST_DONE,%lu,%u\n", (unsigned long)session_id, seq);
}
