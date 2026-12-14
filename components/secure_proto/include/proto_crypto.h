#ifndef PROTO_CRYPTO_H
#define PROTO_CRYPTO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "link_config.h"
#include "mbedtls/gcm.h"
#include "proto_frame.h"

/*
 * MODULE BAO MAT AES-128-GCM (mbedTLS) & CHONG REPLAY
 *
 * Nonce 96-bit (12 byte) duoc ghep tu dong o ca 2 dau (khong ton byte truyen tren song):
 *   [0..3]  : SessionID (4 byte, Little-Endian - luu NVS va tang moi lan GS khoi dong lai)
 *   [4..7]  : SeqID     (4 byte, Little-Endian - tang dan 1, 2, 3...)
 *   [8..11] : "UAV2"    (4 byte co dinh dinh danh giao thuc)
 */

#define PROTO_NONCE_LEN  12

/* Trang thai chong Replay luu o phia UAV Simulator */
typedef struct {
    uint32_t last_session_id;
    uint32_t last_seq_id;
} proto_replay_state_t;

/* Ngu canh AES-128-GCM khoi tao 1 lan va tai su dung qua cac goi tin */
typedef struct {
    mbedtls_gcm_context gcm;
    bool                initialized;
} proto_crypto_ctx_t;

/*
 * Khoi tao ngu canh AES-128-GCM voi khoa 16 byte (goi 1 lan khi khoi dong).
 */
proto_err_t proto_crypto_init(proto_crypto_ctx_t *ctx,
                              const uint8_t key[PROTO_AES_KEY_LEN]);

/*
 * Giai phong ngu canh AES-128-GCM khi khong con su dung.
 */
void proto_crypto_deinit(proto_crypto_ctx_t *ctx);

/*
 * [HAM 1] Ghep Nonce 12 byte tu SessionID va SeqID.
 */
void proto_build_nonce(uint32_t session_id,
                       uint32_t seq_id,
                       uint8_t out_nonce[PROTO_NONCE_LEN]);

/*
 * [HAM 2 - BEN GUI] Ma hoa payload bang AES-128-GCM, tao Tag 16 byte (co AAD bao ve Header),
 * roi dong khung 29 + L byte va tinh CRC-16.
 *
 * - Dau vao: ctx (da init), session_id, seq_id, plaintext & payload_len (16..128 B)
 * - Dau ra : out_buf (khung hoan chinh san sang gui ESP-NOW), out_len (29 + L byte)
 */
proto_err_t proto_encrypt_and_pack(proto_crypto_ctx_t *ctx,
                                   uint32_t session_id,
                                   uint32_t seq_id,
                                   const uint8_t *plaintext,
                                   uint8_t payload_len,
                                   uint8_t *out_buf,
                                   size_t out_buf_size,
                                   size_t *out_len);

/*
 * [HAM 3 - BEN NHAN] Kiem tra day du 4 lop bao ve theo dung thu tu:
 *   1. Mo khung & kiem tra SOF, do dai, CRC-16 (neu sai -> bao CRC_ERROR ngay)
 *   2. Kiem tra so thu tu chong Replay: (session_id, seq_id) phai lon hon goi hop le gan nhat
 *   3. Xac thuc GCM Tag + AAD va giai ma AES-128-GCM (neu sai -> bao AUTH_FAILED)
 *   4. CHI cap nhat replay_state SAU KHI xac thuc thanh cong (chong tan cong gia mao seq cao)
 *
 * - Dau vao: ctx (da init), raw_buf & raw_len (nhan tu ESP-NOW), replay_state
 * - Dau ra : out_plain_frame (chua plaintext da giai ma khi tra ve PROTO_OK)
 *            out_new_session (tuy chon, != NULL -> tra ve true neu vua chuyen sang SessionID moi)
 */
proto_err_t proto_unpack_and_decrypt(proto_crypto_ctx_t *ctx,
                                     const uint8_t *raw_buf,
                                     size_t raw_len,
                                     proto_replay_state_t *replay_state,
                                     proto_frame_t *out_plain_frame,
                                     bool *out_new_session);

#endif /* PROTO_CRYPTO_H */
