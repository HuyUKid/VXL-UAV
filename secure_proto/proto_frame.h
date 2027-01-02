#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "proto_crypto.h"

#define PROTO_HEADER_SIZE 11
#define PROTO_PAYLOAD_SIZE 4
#define PROTO_CRC_SIZE 2
#define PROTO_CIPHERTEXT_OFFSET PROTO_HEADER_SIZE
#define PROTO_FRAME_OVERHEAD (PROTO_HEADER_SIZE + PROTO_CRYPTO_TAG_SIZE + PROTO_CRC_SIZE)
#define PROTO_MAX_FRAME_SIZE 250
#define PROTO_MAX_PAYLOAD_SIZE (PROTO_MAX_FRAME_SIZE - PROTO_FRAME_OVERHEAD)
#define PROTO_ECHO_SIZE 4

typedef struct {
    uint32_t session_id;
    uint32_t seq;
    uint8_t payload_len;
    uint8_t payload[PROTO_MAX_PAYLOAD_SIZE];
} received_frame_t;

typedef enum {
    FRAME_OK,
    FRAME_BAD_LENGTH,
    FRAME_BAD_HEADER,
    FRAME_BAD_CRC,
    FRAME_GCM_FAILED,
} frame_status_t;

uint16_t crc16(const uint8_t *data, size_t len);
size_t build_frame(uint8_t *frame, size_t capacity, uint32_t session_id, uint32_t seq,
                   const uint8_t *payload, size_t payload_len,
                   const uint8_t key[PROTO_CRYPTO_KEY_SIZE], int64_t *encrypt_us);
frame_status_t parse_frame(const uint8_t *data, size_t len,
                           const uint8_t key[PROTO_CRYPTO_KEY_SIZE],
                           received_frame_t *frame, int64_t *decrypt_us);
