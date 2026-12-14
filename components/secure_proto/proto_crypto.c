#include "proto_crypto.h"

#include <string.h>

/* Kiem tra cap (sess, seq) co moi hon trang thai hop le gan nhat khong */
static bool is_newer_packet(uint32_t sess, uint32_t seq, const proto_replay_state_t *state)
{
    if (sess > state->last_session_id) {
        return true; /* Phien moi cua Ground Station (sau khi GS khoi dong lai) */
    }
    if (sess == state->last_session_id && seq > state->last_seq_id) {
        return true; /* Goi tiep theo trong cung phien */
    }
    return false; /* Goi cu hoac bi phat lai (Replay) */
}

proto_err_t proto_crypto_init(proto_crypto_ctx_t *ctx,
                              const uint8_t key[PROTO_AES_KEY_LEN])
{
    if (ctx == NULL || key == NULL) {
        return PROTO_ERR_INVALID_ARG;
    }

    memset(ctx, 0, sizeof(*ctx));
    mbedtls_gcm_init(&ctx->gcm);

    if (mbedtls_gcm_setkey(&ctx->gcm, MBEDTLS_CIPHER_ID_AES, key, PROTO_AES_KEY_LEN * 8) != 0) {
        mbedtls_gcm_free(&ctx->gcm);
        return PROTO_ERR_AUTH_FAIL;
    }

    ctx->initialized = true;
    return PROTO_OK;
}

void proto_crypto_deinit(proto_crypto_ctx_t *ctx)
{
    if (ctx != NULL && ctx->initialized) {
        mbedtls_gcm_free(&ctx->gcm);
        ctx->initialized = false;
    }
}

void proto_build_nonce(uint32_t session_id,
                       uint32_t seq_id,
                       uint8_t out_nonce[PROTO_NONCE_LEN])
{
    proto_write_u32_le(&out_nonce[0], session_id);
    proto_write_u32_le(&out_nonce[4], seq_id);
    out_nonce[8]  = 'U';
    out_nonce[9]  = 'A';
    out_nonce[10] = 'V';
    out_nonce[11] = '2';
}

proto_err_t proto_encrypt_and_pack(proto_crypto_ctx_t *ctx,
                                   uint32_t session_id,
                                   uint32_t seq_id,
                                   const uint8_t *plaintext,
                                   uint8_t payload_len,
                                   uint8_t *out_buf,
                                   size_t out_buf_size,
                                   size_t *out_len)
{
    if (ctx == NULL || !ctx->initialized || plaintext == NULL || out_buf == NULL || out_len == NULL) {
        return PROTO_ERR_INVALID_ARG;
    }
    if (payload_len < PROTO_MIN_PAYLOAD_LEN || payload_len > PROTO_MAX_PAYLOAD_LEN) {
        return PROTO_ERR_BAD_LENGTH;
    }

    /* 1. Tao Header AAD (9 B) va Nonce (12 B) */
    uint8_t aad[PROTO_AAD_LEN];
    uint8_t nonce[PROTO_NONCE_LEN];
    proto_build_aad(session_id, seq_id, payload_len, aad);
    proto_build_nonce(session_id, seq_id, nonce);

    /* 2. Ma hoa plaintext -> ciphertext va sinh GCM Tag 16 byte bang ngu canh mbedTLS tai su dung */
    proto_frame_t enc_frame = {0};
    enc_frame.session_id = session_id;
    enc_frame.seq_id = seq_id;
    enc_frame.payload_len = payload_len;

    /* Luu y: dung buffer input (plaintext) va output (enc_frame.payload) tach biet
     * de tuong thich bo tang toc phan cung AES cua ESP32 / ESP32-S3. */
    int ret = mbedtls_gcm_crypt_and_tag(&ctx->gcm,
                                        MBEDTLS_GCM_ENCRYPT,
                                        payload_len,
                                        nonce, sizeof(nonce),
                                        aad, sizeof(aad),
                                        plaintext,
                                        enc_frame.payload,
                                        PROTO_TAG_LEN,
                                        enc_frame.tag);
    if (ret != 0) {
        return PROTO_ERR_AUTH_FAIL;
    }

    /* 3. Dong khung 29 + L byte va tinh CRC-16 */
    return proto_frame_pack(&enc_frame, out_buf, out_buf_size, out_len);
}

proto_err_t proto_unpack_and_decrypt(proto_crypto_ctx_t *ctx,
                                     const uint8_t *raw_buf,
                                     size_t raw_len,
                                     proto_replay_state_t *replay_state,
                                     proto_frame_t *out_plain_frame,
                                     bool *out_new_session)
{
    if (ctx == NULL || !ctx->initialized || raw_buf == NULL || replay_state == NULL || out_plain_frame == NULL) {
        return PROTO_ERR_INVALID_ARG;
    }
    if (out_new_session != NULL) {
        *out_new_session = false;
    }

    /* Buoc 1: Kiem tra khung (SOF, do dai) va CRC-16 TRUOC khi dung toi mat ma */
    proto_frame_t enc_frame;
    proto_err_t err = proto_frame_unpack(raw_buf, raw_len, &enc_frame);
    if (err != PROTO_OK) {
        return err;
    }

    /* Buoc 2: Kiem tra so thu tu chong Replay (chua cap nhat replay_state o day!) */
    if (!is_newer_packet(enc_frame.session_id, enc_frame.seq_id, replay_state)) {
        return PROTO_ERR_REPLAY;
    }

    /* Buoc 3: Tai tao AAD (9 B) va Nonce (12 B), roi xac thuc Tag & giai ma AES-128-GCM */
    uint8_t aad[PROTO_AAD_LEN];
    uint8_t nonce[PROTO_NONCE_LEN];
    proto_build_aad(enc_frame.session_id, enc_frame.seq_id, enc_frame.payload_len, aad);
    proto_build_nonce(enc_frame.session_id, enc_frame.seq_id, nonce);

    memset(out_plain_frame, 0, sizeof(*out_plain_frame));
    out_plain_frame->session_id = enc_frame.session_id;
    out_plain_frame->seq_id = enc_frame.seq_id;
    out_plain_frame->payload_len = enc_frame.payload_len;
    memcpy(out_plain_frame->tag, enc_frame.tag, PROTO_TAG_LEN);

    int ret = mbedtls_gcm_auth_decrypt(&ctx->gcm,
                                       enc_frame.payload_len,
                                       nonce, sizeof(nonce),
                                       aad, sizeof(aad),
                                       enc_frame.tag, PROTO_TAG_LEN,
                                       enc_frame.payload,        /* ciphertext */
                                       out_plain_frame->payload  /* plaintext */);
    if (ret != 0) {
        /* Xoa sach buffer de khong bao gio ro ri du lieu chua xac thuc */
        memset(out_plain_frame, 0, sizeof(*out_plain_frame));
        return PROTO_ERR_AUTH_FAIL;
    }

    /* Buoc 4: Xac thuc thanh cong -> bay gio moi cap nhat trang thai chong Replay */
    if (enc_frame.session_id > replay_state->last_session_id && out_new_session != NULL) {
        *out_new_session = true;
    }
    replay_state->last_session_id = enc_frame.session_id;
    replay_state->last_seq_id = enc_frame.seq_id;

    return PROTO_OK;
}
