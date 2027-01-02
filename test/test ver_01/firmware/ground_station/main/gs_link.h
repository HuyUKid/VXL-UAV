#pragma once
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

typedef struct {
    const char *outcome;
    int64_t call_us, callback_us, rtt_us, after_callback_us;
    int32_t queue_us, processing_us;
    int status, rssi;
    esp_err_t send_error;
} echo_result_t;

void gs_link_init(const uint8_t *peer);
echo_result_t send_frame_and_wait_echo(const uint8_t *peer, const uint8_t *frame,
                                     size_t length, uint32_t session, uint32_t seq);
