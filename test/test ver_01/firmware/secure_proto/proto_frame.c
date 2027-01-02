#include "proto_frame.h"
#include <string.h>

uint16_t crc16(const uint8_t *data, size_t len)
{
    uint16_t crc = 0xFFFF;
    for (size_t i = 0; i < len; ++i) {
        crc ^= (uint16_t)data[i] << 8;
        for (unsigned bit = 0; bit < 8; ++bit) {
            crc = (uint16_t)((crc << 1) ^ ((crc & 0x8000) ? 0x1021 : 0));
        }
    }
    return crc;
}

static void nonce_from_header(uint8_t *nonce, const uint8_t *header)
{
    memcpy(nonce, header + 2, 8);
    memcpy(nonce + 8, "UAV2", 4);
}

frame_status_t build_frame(uint8_t *out, size_t capacity, uint32_t session, uint32_t seq,
                           const uint8_t *key, const uint8_t *payload, size_t length)
{
    if (length == 0 || length > PROTO_PAYLOAD_MAX || capacity < length + PROTO_OVERHEAD) {
        return FRAME_BAD_LENGTH;
    }
    out[0] = 0xAA;
    out[1] = 0x55;
    write_u32(out + 2, session);
    write_u32(out + 6, seq);
    out[10] = (uint8_t)length;

    uint8_t nonce[PROTO_CRYPTO_NONCE_SIZE];
    nonce_from_header(nonce, out);
    uint8_t *cipher = out + PROTO_HEADER_SIZE;
    if (proto_crypto_encrypt(key, nonce, out, PROTO_HEADER_SIZE,
                             payload, length, cipher, cipher + length) != 0) {
        return FRAME_GCM_FAILED;
    }
    size_t end = length + PROTO_OVERHEAD - 2;
    uint16_t crc = crc16(out, end);
    out[end] = (uint8_t)crc;
    out[end + 1] = (uint8_t)(crc >> 8);
    return FRAME_OK;
}

frame_status_t parse_frame(const uint8_t *data, size_t length, const uint8_t *key,
                           const replay_state_t *replay, received_frame_t *out)
{
    if (length <= PROTO_OVERHEAD || length > PROTO_FRAME_MAX || data[10] != length - PROTO_OVERHEAD) {
        return FRAME_BAD_LENGTH;
    }
    if (data[0] != 0xAA || data[1] != 0x55) {
        return FRAME_BAD_HEADER;
    }
    size_t end = length - 2;
    if (crc16(data, end) != (data[end] | ((uint16_t)data[end + 1] << 8))) {
        return FRAME_BAD_CRC;
    }
    uint32_t session = read_u32(data + 2);
    uint32_t seq = read_u32(data + 6);
    if (session < replay->session ||
        (session == replay->session && (!replay->active || seq <= replay->seq))) {
        return FRAME_REPLAY;
    }
    uint8_t nonce[PROTO_CRYPTO_NONCE_SIZE];
    nonce_from_header(nonce, data);
    const uint8_t *cipher = data + PROTO_HEADER_SIZE;
    if (proto_crypto_decrypt(key, nonce, data, PROTO_HEADER_SIZE, cipher,
                             data[10], cipher + data[10], out->payload) != 0) {
        return FRAME_GCM_FAILED;
    }
    out->session = session;
    out->seq = seq;
    out->length = data[10];
    return FRAME_OK;
}
