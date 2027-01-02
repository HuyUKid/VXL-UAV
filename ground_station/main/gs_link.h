#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

typedef enum {
    ECHO_OK,
    ECHO_SEND_FAILED,
    ECHO_TIMEOUT,
    ECHO_MISMATCH,
    ECHO_TX_CB_TIMEOUT,
} echo_status_t;

typedef struct {
    echo_status_t status;
    esp_err_t send_error;
    uint32_t received_seq;
    int64_t rtt_us;
    int64_t tx_call_us;
    int64_t tx_cb_us;
    bool mac_ack;
} echo_result_t;

void gs_link_init(const uint8_t *peer_mac);

echo_result_t send_frame_and_wait_echo(const uint8_t *peer_mac,
                                      const uint8_t *frame,
                                      size_t frame_len,
                                      uint32_t expected_seq);
