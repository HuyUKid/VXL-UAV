#ifndef PROTO_BENCH_MODES_H
#define PROTO_BENCH_MODES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "proto_crypto.h"
#include "proto_frame.h"

/*
 * 4 CHE DO THUC THI DE SO SANH:
 *   SW_C   : AES-128-GCM + GHASH + CRC16 viet bang C thuan (khong bang tra, khong Assembly, khong HW)
 *   SW_ASM : T-table AES-128 + 4-bit Shoup GHASH + LUT CRC16 co toi uu Xtensa Inline Assembly
 *   HW_C   : Bo tang toc phan cung AES-128-GCM (mbedTLS HW) + CRC16 C thuan (khong Assembly)
 *   HW_ASM : Bo tang toc phan cung AES-128-GCM (mbedTLS HW) + LUT CRC16 toi uu Xtensa Assembly
 */
typedef enum {
    PROTO_MODE_SW_C   = 0,
    PROTO_MODE_SW_ASM = 1,
    PROTO_MODE_HW_C   = 2,
    PROTO_MODE_HW_ASM = 3,
} proto_bench_mode_t;

typedef struct {
    proto_crypto_ctx_t hw_ctx;
    uint8_t            rk_bytes[176];
    uint32_t           rk_words[44];
    uint8_t            h_subkey[16];
    uint64_t           ghash_hh[16];
    uint64_t           ghash_hl[16];
    bool               initialized;
} proto_bench_ctx_t;

const char *proto_bench_mode_name(proto_bench_mode_t mode);

proto_err_t proto_bench_init(proto_bench_ctx_t *ctx,
                             const uint8_t key[PROTO_AES_KEY_LEN]);

void proto_bench_deinit(proto_bench_ctx_t *ctx);

uint16_t proto_crc16_ccitt_asm(const uint8_t *data, size_t len);

proto_err_t proto_bench_encrypt_and_pack(proto_bench_ctx_t *ctx,
                                         proto_bench_mode_t mode,
                                         uint32_t session_id,
                                         uint32_t seq_id,
                                         const uint8_t *plaintext,
                                         uint8_t payload_len,
                                         uint8_t *out_buf,
                                         size_t out_buf_size,
                                         size_t *out_len);

proto_err_t proto_bench_unpack_and_decrypt(proto_bench_ctx_t *ctx,
                                           proto_bench_mode_t mode,
                                           const uint8_t *raw_buf,
                                           size_t raw_len,
                                           proto_replay_state_t *replay_state,
                                           proto_frame_t *out_plain_frame,
                                           bool *out_new_session);

/* Tu kiem tra ca 4 che do sinh ra cung 1 wire-frame va giai ma dung tuyet doi */
bool proto_bench_self_test(proto_bench_ctx_t *ctx);

#endif /* PROTO_BENCH_MODES_H */
