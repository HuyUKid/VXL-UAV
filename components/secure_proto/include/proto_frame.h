#ifndef PROTO_FRAME_H
#define PROTO_FRAME_H

#include <stddef.h>
#include <stdint.h>

/*
 * CAU TRUC KHUNG BAN TIN UAV-2 (Overhead co dinh = 29 byte/goi)
 *
 *  [0..1]       : SOF          (2 byte: 0xAA, 0x55)
 *  [2..5]       : SessionID    (4 byte, Little-Endian)  \
 *  [6..9]       : SeqID        (4 byte, Little-Endian)   |-- AAD = 9 byte (xac thuc AES-GCM)
 *  [10]         : Payload Len  (1 byte: 16..128)        /
 *  [11..11+L-1] : Ciphertext   (L byte: du lieu da ma hoa AES-128-GCM)
 *  [11+L..26+L] : GCM Tag      (16 byte: the xac thuc AEAD)
 *  [27+L..28+L] : CRC16-CCITT  (2 byte, Little-Endian: tinh tu byte 0 den het GCM Tag)
 *
 * Tong kich thuoc goi = 29 + L (45..157 byte <= 250 byte gioi han ESP-NOW v1.0)
 */

#define PROTO_SOF_0             0xAA
#define PROTO_SOF_1             0x55

#define PROTO_HEADER_LEN        11   /* SOF(2) + SessionID(4) + SeqID(4) + Len(1) */
#define PROTO_AAD_LEN           9    /* SessionID(4) + SeqID(4) + Len(1) */
#define PROTO_TAG_LEN           16   /* GCM Auth Tag */
#define PROTO_CRC_LEN           2    /* CRC-16/CCITT-FALSE */
#define PROTO_OVERHEAD_LEN      (PROTO_HEADER_LEN + PROTO_TAG_LEN + PROTO_CRC_LEN) /* = 29 byte */

#define PROTO_MIN_PAYLOAD_LEN   16
#define PROTO_MAX_PAYLOAD_LEN   221
#define PROTO_MAX_FRAME_LEN     (PROTO_OVERHEAD_LEN + PROTO_MAX_PAYLOAD_LEN) /* = 250 byte (tran ESP-NOW v1.0) */

/* Ma loai du lieu dat o byte dau tien ben trong Payload (de de mo rong cam bien) */
#define PAYLOAD_TYPE_DEMO_CMD      0x01  /* Lenh mo phong hien tai */
#define PAYLOAD_TYPE_TILT_SENSOR   0x02  /* Chua san cho module cam bien goc nghieng sau nay */

/* Ma ket qua khi dong goi, mo goi, xac thuc hoac kiem tra replay */
typedef enum {
    PROTO_OK = 0,
    PROTO_ERR_INVALID_ARG,   /* Con tro NULL hoac buffer qua nho */
    PROTO_ERR_BAD_SOF,       /* Sai 2 byte dau khung (khong phai 0xAA 0x55) */
    PROTO_ERR_BAD_LENGTH,    /* Do dai payload ngoai khoang 16..128 hoac khung bi thieu/thua byte */
    PROTO_ERR_BAD_CRC,       /* Sai ma kiem tra CRC-16 (goi tin bi loi bit tren duong truyen) */
    PROTO_ERR_REPLAY,        /* Goi tin cu / trung lap (SessionID, SeqID <= goi hop le gan nhat) */
    PROTO_ERR_AUTH_FAIL      /* Xac thuc AES-128-GCM that bai (bi sua doi hoac sai khoa AES) */
} proto_err_t;

/* Cau truc du lieu sau khi giai nen khung (dung trong RAM, KHONG gui truc tiep struct nay) */
typedef struct {
    uint32_t session_id;
    uint32_t seq_id;
    uint8_t  payload_len;
    uint8_t  payload[PROTO_MAX_PAYLOAD_LEN];
    uint8_t  tag[PROTO_TAG_LEN];
} proto_frame_t;

/* Cac ham doc/ghi so nguyen Little-Endian dung chung cho ca giao thuc va firmware */
static inline void proto_write_u16_le(uint8_t *buf, uint16_t val)
{
    buf[0] = (uint8_t)(val & 0xFF);
    buf[1] = (uint8_t)((val >> 8) & 0xFF);
}

static inline uint16_t proto_read_u16_le(const uint8_t *buf)
{
    return (uint16_t)buf[0] | ((uint16_t)buf[1] << 8);
}

static inline void proto_write_u32_le(uint8_t *buf, uint32_t val)
{
    buf[0] = (uint8_t)(val & 0xFF);
    buf[1] = (uint8_t)((val >> 8) & 0xFF);
    buf[2] = (uint8_t)((val >> 16) & 0xFF);
    buf[3] = (uint8_t)((val >> 24) & 0xFF);
}

static inline uint32_t proto_read_u32_le(const uint8_t *buf)
{
    return (uint32_t)buf[0] |
           ((uint32_t)buf[1] << 8) |
           ((uint32_t)buf[2] << 16) |
           ((uint32_t)buf[3] << 24);
}

/*
 * [HAM 1] Tinh ma CRC-16/CCITT-FALSE (Poly 0x1021, Init 0xFFFF, XorOut 0x0000).
 */
uint16_t proto_crc16_ccitt(const uint8_t *data, size_t len);

/*
 * [HAM 2] Tao mang AAD 9 byte (SessionID + SeqID + PayloadLen, Little-Endian)
 * dung chung cho ca ben ma hoa va ben giai ma AES-128-GCM.
 */
void proto_build_aad(uint32_t session_id,
                     uint32_t seq_id,
                     uint8_t payload_len,
                     uint8_t out_aad[PROTO_AAD_LEN]);

/*
 * [HAM 3] Dong goi (Serialize) du lieu thanh mang byte chuan 29 + L byte + CRC-16.
 */
proto_err_t proto_frame_pack(const proto_frame_t *frame,
                             uint8_t *out_buf,
                             size_t out_buf_size,
                             size_t *out_len);

/*
 * [HAM 4] Mo goi (Deserialize) & kiem tra SOF, do dai va CRC-16.
 */
proto_err_t proto_frame_unpack(const uint8_t *raw_buf,
                               size_t raw_len,
                               proto_frame_t *out_frame);

/* Chuyen ma loi proto_err_t thanh chuoi de in log de hieu */
const char *proto_err_to_str(proto_err_t err);

#endif /* PROTO_FRAME_H */
