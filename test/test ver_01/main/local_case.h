#pragma once

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include "esp_timer.h"
#include "proto_frame.h"

static const uint8_t fixture_key[PROTO_CRYPTO_KEY_SIZE] = {0x08, 0xA1};

static inline bool build_fixture(uint8_t frame[PROTO_FRAME_MAX], uint32_t session,
                                 uint32_t seq, size_t size)
{
    uint8_t payload[128];
    for (size_t i = 0; i < size; ++i) {
        payload[i] = (uint8_t)(seq + i);
    }
    received_frame_t decoded;
    const replay_state_t fresh = {0};
    return build_frame(frame, PROTO_FRAME_MAX, session, seq, fixture_key, payload, size) == FRAME_OK &&
           parse_frame(frame, size + PROTO_OVERHEAD, fixture_key, &fresh, &decoded) == FRAME_OK &&
           decoded.session == session && decoded.seq == seq && decoded.length == size &&
           memcmp(decoded.payload, payload, size) == 0;
}

static inline unsigned check_rejection(const char *group, unsigned sample,
                                       const uint8_t *frame, size_t size,
                                       const replay_state_t *state, frame_status_t expected,
                                       bool fixture_ok)
{
    received_frame_t decoded;
    int actual = -1;
    int64_t elapsed = -1;
    if (fixture_ok) {
        const int64_t started = esp_timer_get_time();
        actual = parse_frame(frame, size + PROTO_OVERHEAD, fixture_key, state, &decoded);
        elapsed = esp_timer_get_time() - started;
    }
    const bool passed = actual == (int)expected;
    printf("TEST8_CASE,%s,%u,%zu,%d,%d,%" PRId64 ",%d\n",
           group, sample, size, expected, actual, elapsed, passed);
    return passed;
}

static inline void finish_test(unsigned id, unsigned passed)
{
    printf("TEST8_RESULT,%u,%u,100,%s\n", id, passed, passed == 100 ? "PASS" : "FAIL");
}
