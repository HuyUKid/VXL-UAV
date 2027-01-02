#include "proto_frame.h"
#include <string.h>
#include "esp_timer.h"

uint16_t crc16(const uint8_t *data, size_t len)
{
    uint16_t crc = 0xFFFF;

    for (size_t i = 0; i < len; i++) {
        crc ^= (uint16_t)((uint16_t)data[i] << 8);

        for (int bit = 0; bit < 8; bit++) {
            if (crc & 0x8000u) {
                crc = (uint16_t)((crc << 1) ^ 0x1021u);
            } else {
                crc = (uint16_t)(crc << 1);
            }
        }
    }

    return crc;
}

static void make_uav2_nonce(uint8_t nonce[PROTO_CRYPTO_NONCE_SIZE],
                            const uint8_t *header)
{
    static const uint8_t identifier[4] = {'U', 'A', 'V', '2'};

    memcpy(nonce, header + 2, 8);
    memcpy(nonce + 8, identifier, sizeof(identifier));
}

size_t build_frame(uint8_t *frame, size_t capacity, uint32_t session_id, uint32_t seq,
                   const uint8_t *payload, size_t payload_len,
                   const uint8_t key[PROTO_CRYPTO_KEY_SIZE], int64_t *encrypt_us)
{
    *encrypt_us = 0;
    if (payload_len == 0 || payload_len > PROTO_MAX_PAYLOAD_SIZE ||
            capacity < PROTO_FRAME_OVERHEAD + payload_len) {
        return 0;
    }

    size_t tag_offset = PROTO_CIPHERTEXT_OFFSET + payload_len;
    size_t crc_offset = tag_offset + PROTO_CRYPTO_TAG_SIZE;
    uint8_t nonce[PROTO_CRYPTO_NONCE_SIZE];

    frame[0] = 0xAA;
    frame[1] = 0x55;

    frame[2] = (uint8_t)session_id;
    frame[3] = (uint8_t)(session_id >> 8);
    frame[4] = (uint8_t)(session_id >> 16);
    frame[5] = (uint8_t)(session_id >> 24);

    frame[6] = (uint8_t)seq;
    frame[7] = (uint8_t)(seq >> 8);
    frame[8] = (uint8_t)(seq >> 16);
    frame[9] = (uint8_t)(seq >> 24);

    frame[10] = (uint8_t)payload_len;

    make_uav2_nonce(nonce, frame);

    int64_t started_us = esp_timer_get_time();
    int rc = proto_crypto_encrypt(
        key, nonce,
        frame, PROTO_HEADER_SIZE,
        payload, payload_len,
        &frame[PROTO_CIPHERTEXT_OFFSET],
        &frame[tag_offset]);
    *encrypt_us = esp_timer_get_time() - started_us;

    if (rc != 0) {
        return 0;
    }

    uint16_t crc = crc16(frame, crc_offset);
    frame[crc_offset] = (uint8_t)crc;
    frame[crc_offset + 1] = (uint8_t)(crc >> 8);

    return crc_offset + PROTO_CRC_SIZE;
}

frame_status_t parse_frame(const uint8_t *data, size_t len,
                           const uint8_t key[PROTO_CRYPTO_KEY_SIZE],
                           received_frame_t *frame, int64_t *decrypt_us)
{
    *decrypt_us = 0;
    if (len <= PROTO_FRAME_OVERHEAD || len > PROTO_MAX_FRAME_SIZE) {
        return FRAME_BAD_LENGTH;
    }

    size_t payload_len = len - PROTO_FRAME_OVERHEAD;
    if (data[0] != 0xAA || data[1] != 0x55 || data[10] != payload_len) {
        return FRAME_BAD_HEADER;
    }

    size_t crc_offset = len - PROTO_CRC_SIZE;
    size_t tag_offset = crc_offset - PROTO_CRYPTO_TAG_SIZE;
    uint16_t received_crc = (uint16_t)data[crc_offset]
                          | ((uint16_t)data[crc_offset + 1] << 8);

    if (received_crc != crc16(data, crc_offset)) {
        return FRAME_BAD_CRC;
    }

    uint8_t nonce[PROTO_CRYPTO_NONCE_SIZE];
    received_frame_t decoded = {0};

    make_uav2_nonce(nonce, data);

    int64_t started_us = esp_timer_get_time();
    int rc = proto_crypto_decrypt(
        key, nonce,
        data, PROTO_HEADER_SIZE,
        &data[PROTO_CIPHERTEXT_OFFSET], payload_len,
        &data[tag_offset],
        decoded.payload);
    *decrypt_us = esp_timer_get_time() - started_us;

    if (rc != 0) {
        return FRAME_GCM_FAILED;
    }

    decoded.session_id = (uint32_t)data[2]
                       | ((uint32_t)data[3] << 8)
                       | ((uint32_t)data[4] << 16)
                       | ((uint32_t)data[5] << 24);

    decoded.seq = (uint32_t)data[6]
                | ((uint32_t)data[7] << 8)
                | ((uint32_t)data[8] << 16)
                | ((uint32_t)data[9] << 24);

    decoded.payload_len = (uint8_t)payload_len;
    *frame = decoded;
    return FRAME_OK;
}
