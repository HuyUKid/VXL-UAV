#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "proto_crypto.h"

#define PROTO_HEADER_SIZE 11
#define PROTO_OVERHEAD (PROTO_HEADER_SIZE + PROTO_CRYPTO_TAG_SIZE + 2)
#define PROTO_FRAME_MAX 250
#define PROTO_PAYLOAD_MAX (PROTO_FRAME_MAX - PROTO_OVERHEAD)
#define TEST_ECHO_SIZE 20
#define TEST_COUNT 240

typedef enum {
    FRAME_OK, FRAME_BAD_LENGTH, FRAME_BAD_HEADER, FRAME_BAD_CRC,
    FRAME_GCM_FAILED, FRAME_REPLAY, FRAME_STORAGE_ERROR,
} frame_status_t;

typedef struct {
    uint32_t session, seq;
    bool active;
} replay_state_t;

typedef struct {
    uint32_t session, seq;
    uint8_t payload[PROTO_PAYLOAD_MAX];
    size_t length;
} received_frame_t;

static inline uint32_t read_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static inline void write_u32(uint8_t *out, uint32_t value)
{
    for (unsigned i = 0; i < 4; ++i) {
        out[i] = (uint8_t)(value >> (8 * i));
    }
}

uint16_t crc16(const uint8_t *data, size_t len);
frame_status_t build_frame(uint8_t *out, size_t capacity, uint32_t session, uint32_t seq,
                           const uint8_t *key, const uint8_t *payload, size_t length);
frame_status_t parse_frame(const uint8_t *data, size_t length, const uint8_t *key,
                           const replay_state_t *replay, received_frame_t *out);
void test_metrics(const char *node, const char *stage);
void test_local(const char *node);
