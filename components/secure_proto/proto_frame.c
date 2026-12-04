#include "proto_frame.h"

#include <string.h>

/* --- Cac ham nho doc/ghi so nguyen theo thu tu Little-Endian (byte thap truoc) --- */

static void write_u16_le(uint8_t *buf, uint16_t val)
{
    buf[0] = (uint8_t)(val & 0xFF);
    buf[1] = (uint8_t)((val >> 8) & 0xFF);
}

static uint16_t read_u16_le(const uint8_t *buf)
{
    return (uint16_t)buf[0] | ((uint16_t)buf[1] << 8);
}

static void write_u32_le(uint8_t *buf, uint32_t val)
{
    buf[0] = (uint8_t)(val & 0xFF);
    buf[1] = (uint8_t)((val >> 8) & 0xFF);
    buf[2] = (uint8_t)((val >> 16) & 0xFF);
    buf[3] = (uint8_t)((val >> 24) & 0xFF);
}

static uint32_t read_u32_le(const uint8_t *buf)
{
    return (uint32_t)buf[0] |
           ((uint32_t)buf[1] << 8) |
           ((uint32_t)buf[2] << 16) |
           ((uint32_t)buf[3] << 24);
}

/* --- Cac ham chinh cua giao thuc --- */

uint16_t proto_crc16_ccitt(const uint8_t *data, size_t len)
{
    uint16_t crc = 0xFFFF; /* Gia tri khoi tao cua CRC-16/CCITT-FALSE */

    for (size_t i = 0; i < len; i++) {
        crc ^= ((uint16_t)data[i] << 8);
        for (int bit = 0; bit < 8; bit++) {
            if (crc & 0x8000) {
                crc = (uint16_t)((crc << 1) ^ 0x1021);
            } else {
                crc <<= 1;
            }
        }
    }
    return crc;
}

void proto_build_aad(uint32_t session_id,
                     uint32_t seq_id,
                     uint8_t payload_len,
                     uint8_t out_aad[PROTO_AAD_LEN])
{
    write_u32_le(&out_aad[0], session_id);
    write_u32_le(&out_aad[4], seq_id);
    out_aad[8] = payload_len;
}

proto_err_t proto_frame_pack(const proto_frame_t *frame,
                             uint8_t *out_buf,
                             size_t out_buf_size,
                             size_t *out_len)
{
    if (frame == NULL || out_buf == NULL || out_len == NULL) {
        return PROTO_ERR_INVALID_ARG;
    }

    /* Kiem tra do dai payload nam trong khoang 16..128 byte */
    if (frame->payload_len < PROTO_MIN_PAYLOAD_LEN ||
        frame->payload_len > PROTO_MAX_PAYLOAD_LEN) {
        return PROTO_ERR_BAD_LENGTH;
    }

    size_t total_len = PROTO_OVERHEAD_LEN + frame->payload_len;
    if (out_buf_size < total_len) {
        return PROTO_ERR_INVALID_ARG;
    }

    /* 1. Ghi Header (11 byte): SOF + SessionID + SeqID + PayloadLen */
    out_buf[0] = PROTO_SOF_0;
    out_buf[1] = PROTO_SOF_1;
    write_u32_le(&out_buf[2], frame->session_id);
    write_u32_le(&out_buf[6], frame->seq_id);
    out_buf[10] = frame->payload_len;

    /* 2. Ghi Payload / Ciphertext (16..128 byte) */
    memcpy(&out_buf[PROTO_HEADER_LEN], frame->payload, frame->payload_len);

    /* 3. Ghi GCM Tag (16 byte) */
    size_t tag_offset = PROTO_HEADER_LEN + frame->payload_len;
    memcpy(&out_buf[tag_offset], frame->tag, PROTO_TAG_LEN);

    /* 4. Tinh va ghi CRC-16 tren toan bo khung tu SOF den het GCM Tag */
    size_t crc_offset = tag_offset + PROTO_TAG_LEN;
    uint16_t crc = proto_crc16_ccitt(out_buf, crc_offset);
    write_u16_le(&out_buf[crc_offset], crc);

    *out_len = total_len;
    return PROTO_OK;
}

proto_err_t proto_frame_unpack(const uint8_t *raw_buf,
                               size_t raw_len,
                               proto_frame_t *out_frame)
{
    if (raw_buf == NULL || out_frame == NULL) {
        return PROTO_ERR_INVALID_ARG;
    }

    /* 1. Kiem tra kich thuoc toi thieu cua mot khung hop le (29 + 16 = 45 byte) */
    if (raw_len < (PROTO_OVERHEAD_LEN + PROTO_MIN_PAYLOAD_LEN) ||
        raw_len > PROTO_MAX_FRAME_LEN) {
        return PROTO_ERR_BAD_LENGTH;
    }

    /* 2. Kiem tra 2 byte dau khung (SOF = 0xAA 0x55) */
    if (raw_buf[0] != PROTO_SOF_0 || raw_buf[1] != PROTO_SOF_1) {
        return PROTO_ERR_BAD_SOF;
    }

    /* 3. Kiem tra Payload Len co nam trong 16..128 va khop voi tong so byte nhan duoc khong */
    uint8_t payload_len = raw_buf[10];
    if (payload_len < PROTO_MIN_PAYLOAD_LEN || payload_len > PROTO_MAX_PAYLOAD_LEN) {
        return PROTO_ERR_BAD_LENGTH;
    }

    size_t expected_len = PROTO_OVERHEAD_LEN + payload_len;
    if (raw_len != expected_len) {
        return PROTO_ERR_BAD_LENGTH;
    }

    /* 4. Kiem tra CRC-16 truoc khi doc/giai ma du lieu */
    size_t crc_offset = PROTO_HEADER_LEN + payload_len + PROTO_TAG_LEN;
    uint16_t expected_crc = proto_crc16_ccitt(raw_buf, crc_offset);
    uint16_t received_crc = read_u16_le(&raw_buf[crc_offset]);
    if (expected_crc != received_crc) {
        return PROTO_ERR_BAD_CRC;
    }

    /* 5. Khung hop le -> tach tung truong ra struct out_frame */
    memset(out_frame, 0, sizeof(*out_frame));
    out_frame->session_id = read_u32_le(&raw_buf[2]);
    out_frame->seq_id = read_u32_le(&raw_buf[6]);
    out_frame->payload_len = payload_len;
    memcpy(out_frame->payload, &raw_buf[PROTO_HEADER_LEN], payload_len);
    memcpy(out_frame->tag, &raw_buf[PROTO_HEADER_LEN + payload_len], PROTO_TAG_LEN);

    return PROTO_OK;
}

const char *proto_err_to_str(proto_err_t err)
{
    switch (err) {
        case PROTO_OK:              return "OK";
        case PROTO_ERR_INVALID_ARG: return "INVALID_ARG";
        case PROTO_ERR_BAD_SOF:     return "BAD_SOF";
        case PROTO_ERR_BAD_LENGTH:  return "BAD_LENGTH";
        case PROTO_ERR_BAD_CRC:     return "CRC_ERROR";
        case PROTO_ERR_REPLAY:      return "REPLAY_DETECTED";
        case PROTO_ERR_AUTH_FAIL:   return "AUTH_FAILED";
        default:                    return "UNKNOWN";
    }
}
