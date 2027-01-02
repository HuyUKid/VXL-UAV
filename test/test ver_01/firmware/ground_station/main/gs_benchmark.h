#pragma once

#include <stdint.h>
#include "proto_crypto.h"

void gs_benchmark_run(
    const uint8_t *peer_mac,
    uint32_t session_id,
    const uint8_t key[PROTO_CRYPTO_KEY_SIZE]);
