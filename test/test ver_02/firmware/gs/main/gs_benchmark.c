#include "gs_benchmark.h"

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "gs_link.h"
#include "proto_frame.h"
#include <string.h>

#ifdef UAV_RAM_PROFILE
#include "ram_probe.h"
#endif

enum {
    GS_MODE_NORMAL,
    GS_MODE_SWEEP,
};

#ifdef TEST02_SWEEP
#define GS_MODE GS_MODE_SWEEP
#else
#define GS_MODE GS_MODE_NORMAL
#endif

#ifdef GS_DISTANCE_CM
static void gs_run_distance(const uint8_t *peer_mac, uint32_t session_id,
                            const uint8_t key[PROTO_CRYPTO_KEY_SIZE])
{
    enum { PACKETS_PER_SIZE = 50, MAX_PAYLOAD_BYTES = 128, PERIOD_MS = 100 };
    static const size_t sizes[] = {16, 32, 64, MAX_PAYLOAD_BYTES};
    const size_t size_count = sizeof(sizes) / sizeof(sizes[0]);
    const size_t packet_count = PACKETS_PER_SIZE * size_count;
    static uint8_t payload[MAX_PAYLOAD_BYTES];
    static uint8_t frame[PROTO_MAX_FRAME_SIZE];
    const char *reason = "COMPLETE";

    memset(payload, 0xA5, sizeof(payload));
    ESP_LOGI("GS", "DIST_START session=%lu distance_cm=%u planned=%zu period_ms=%u",
             (unsigned long)session_id, (unsigned)GS_DISTANCE_CM,
             packet_count, (unsigned)PERIOD_MS);

    for (uint32_t seq = 1; seq <= packet_count; ++seq) {
        int64_t started_us = esp_timer_get_time();
        int64_t encrypt_us;
        size_t payload_len = sizes[(seq - 1) % size_count];
        size_t frame_len = build_frame(frame, sizeof(frame), session_id, seq,
                                       payload, payload_len, key, &encrypt_us);
        if (frame_len == 0) {
            reason = "PACK_FAILED";
            break;
        }

        echo_result_t result = send_frame_and_wait_echo(peer_mac, frame, frame_len, seq);
        ESP_LOGI("GS", "DIST_PACKET session=%lu seq=%lu payload_b=%zu frame_b=%zu "
                       "enc_us=%lld submitted=%u echo=%u rtt_us=%lld",
                 (unsigned long)session_id, (unsigned long)seq, payload_len, frame_len,
                 (long long)encrypt_us,
                 (unsigned)(result.status != ECHO_SEND_FAILED),
                 (unsigned)(result.status == ECHO_OK), (long long)result.rtt_us);

        if (result.status == ECHO_TX_CB_TIMEOUT) {
            reason = "TX_CB_TIMEOUT";
            break;
        }
        if (seq < packet_count) {
            int64_t remaining_us = PERIOD_MS * 1000LL - (esp_timer_get_time() - started_us);
            if (remaining_us > 0) {
                TickType_t delay = pdMS_TO_TICKS((remaining_us + 999) / 1000);
                vTaskDelay(delay > 0 ? delay : 1);
            }
        }
    }

    ESP_LOGI("GS", "DIST_END session=%lu reason=%s", (unsigned long)session_id, reason);
}
#endif

static void gs_run_size_sweep(const uint8_t *peer_mac, uint32_t session_id,
                              const uint8_t key[PROTO_CRYPTO_KEY_SIZE])
{
    enum { ATTEMPTS_PER_ROUND = 5 };

    static uint8_t payload[PROTO_MAX_PAYLOAD_SIZE + 1];
    static uint8_t frame[PROTO_MAX_FRAME_SIZE];
    uint32_t seq = 0;
    size_t last_with_echo = 0;

    memset(payload, 0xA5, sizeof(payload));
    ESP_LOGI("GS", "SWEEP_START session=%lu overhead_b=%u", (unsigned long)session_id,
             (unsigned)PROTO_FRAME_OVERHEAD);

    for (size_t size = PROTO_PAYLOAD_SIZE; size <= sizeof(payload); ++size) {
        unsigned attempts = 0;
        unsigned api_accepted = 0;
        unsigned mac_ok = 0;
        unsigned echoes = 0;

        for (unsigned round = 0; round < 2 && echoes == 0; ++round) {
            for (unsigned i = 0; i < ATTEMPTS_PER_ROUND; ++i) {
                ++seq;
                int64_t encrypt_us;
                size_t frame_len = build_frame(
                    frame, sizeof(frame), session_id, seq,
                    payload, size, key, &encrypt_us);

                if (frame_len == 0) {
                    const char *reason = size > PROTO_MAX_PAYLOAD_SIZE
                        ? "FRAME_LIMIT" : "PACK_FAILED";
                    ESP_LOGW("GS",
                             "SWEEP_STOP reason=%s payload_b=%zu "
                             "required_frame_b=%zu last_with_echo_b=%zu",
                             reason, size, size + PROTO_FRAME_OVERHEAD,
                             last_with_echo);
                    return;
                }

                echo_result_t result = send_frame_and_wait_echo(
                    peer_mac, frame, frame_len, seq);

                ++attempts;
                api_accepted += result.status != ECHO_SEND_FAILED;
                mac_ok += result.tx_cb_us >= 0 && result.mac_ack;
                echoes += result.status == ECHO_OK;

                ESP_LOGI("GS",
                         "SWEEP_PACKET seq=%lu payload_b=%zu frame_b=%zu "
                         "status=%d send_error=%s rtt_us=%lld",
                         (unsigned long)seq, size, frame_len,
                         (int)result.status, esp_err_to_name(result.send_error),
                         (long long)result.rtt_us);

                if (result.status == ECHO_TX_CB_TIMEOUT) {
                    ESP_LOGE("GS", "SWEEP_ABORT reason=TX_CB_TIMEOUT seq=%lu",
                             (unsigned long)seq);
                    return;
                }

                vTaskDelay(pdMS_TO_TICKS(100));
            }
        }

        ESP_LOGI("GS",
                 "SWEEP_RESULT payload_b=%zu attempts=%u api_accepted=%u "
                 "mac_ok=%u echoes=%u",
                 size, attempts, api_accepted, mac_ok, echoes);

        if (echoes == 0) {
            ESP_LOGW("GS", "SWEEP_STOP reason=%s payload_b=%zu last_with_echo_b=%zu",
                     api_accepted == 0 ? "SEND_API_FAILED" : "NO_ECHO",
                     size, last_with_echo);
            return;
        }

        last_with_echo = size;
    }
}

void gs_benchmark_run(
    const uint8_t *peer_mac,
    uint32_t session_id,
    const uint8_t key[PROTO_CRYPTO_KEY_SIZE])
{
#ifdef GS_DISTANCE_CM
    gs_run_distance(peer_mac, session_id, key);
    return;
#endif
    if (GS_MODE == GS_MODE_SWEEP) {
        gs_run_size_sweep(peer_mac, session_id, key);
        return;
    }

    static const uint8_t payload[] = {0x11, 0x22, 0x33, 0x44};
    uint8_t data[PROTO_MAX_FRAME_SIZE];
    uint32_t count = 0;
#ifdef UAV_RAM_PROFILE
    bool first_echo = true;
#endif

    while (1) {
        if (count == UINT32_MAX) {
            ESP_LOGE("GS", "Sequence limit reached");
            return;
        }

        count++;
        int64_t encrypt_us;
        int64_t pack_start_us = esp_timer_get_time();

        size_t frame_len = build_frame(
            data, sizeof(data), session_id, count,
            payload, sizeof(payload), key, &encrypt_us);

        int64_t pack_us = esp_timer_get_time() - pack_start_us;

        if (frame_len == 0) {
            ESP_LOGE("GS", "Frame build failed for SEQ #%lu", (unsigned long)count);
            vTaskDelay(pdMS_TO_TICKS(1000));
            continue;
        }

        echo_result_t result = send_frame_and_wait_echo(
            peer_mac, data, frame_len, count);

#ifdef UAV_RAM_PROFILE
        if (first_echo && result.status == ECHO_OK) {
            ram_probe_checkpoint("AFTER_FIRST_ECHO");
            first_echo = false;
        }
#endif
        ESP_LOGI("GS",
         "TIMING SESSION %lu SEQ #%lu | INPUT %zu B | CIPHERTEXT %zu B | "
         "FRAME %zu B | ENC %lld us | PACK %lld us | TX_CALL %lld us",
         (unsigned long)session_id, (unsigned long)count,
         sizeof(payload), sizeof(payload), frame_len,
         (long long)encrypt_us, (long long)pack_us,
         (long long)result.tx_call_us);
        const char *mac_status = "N/A";
        if (result.tx_cb_us >= 0) {
            mac_status = result.mac_ack ? "OK" : "FAIL";
        }

        ESP_LOGI("GS", "LINK SESSION %lu SEQ #%lu | TX_CB %lld us | MAC=%s",
         (unsigned long)session_id, (unsigned long)count,
         (long long)result.tx_cb_us, mac_status);

        switch (result.status) {
        case ECHO_OK:
            ESP_LOGI("GS", "SEQ #%lu | RTT = %lld us",
                    (unsigned long)count, (long long)result.rtt_us);
            break;

        case ECHO_SEND_FAILED:
            ESP_LOGW("GS", "TX #%lu: %s",
                    (unsigned long)count, esp_err_to_name(result.send_error));
            break;

        case ECHO_TIMEOUT:
            ESP_LOGW("GS", "TIMEOUT #%lu", (unsigned long)count);
            break;

        case ECHO_MISMATCH:
            ESP_LOGW("GS", "ECHO mismatch: expected %lu, received %lu",
                    (unsigned long)count, (unsigned long)result.received_seq);
            break;
        case ECHO_TX_CB_TIMEOUT:
            ESP_LOGE("GS", "SEQ #%lu | Chua nhan callback gui. Reset GS de do lai.",
                     (unsigned long)count);
            return;
        }
        vTaskDelay(pdMS_TO_TICKS(1000));
    }

}
