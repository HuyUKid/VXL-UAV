#include "payload_source.h"

#include <stdio.h>
#include <string.h>
#include "proto_frame.h"

static const char *DEMO_CMDS[] = {
    "START",
    "MOVE_FORWARD",
    "MOVE_BACKWARD",
    "GET_STATUS",
    "STOP"
};

/*
 * Tao payload mo phong dung do dai target_len (16, 32, 64 hoac 128 byte).
 * - Byte [0]      : PAYLOAD_TYPE_DEMO_CMD (0x01)
 * - Byte [1..L-1] : Chuoi lenh mo phong, phan du dem bang 0x00 cho du target_len byte
 */
uint8_t payload_build_demo(uint32_t seq_id, uint8_t target_len, uint8_t *out_buf)
{
    if (out_buf == NULL ||
        target_len < PROTO_MIN_PAYLOAD_LEN ||
        target_len > PROTO_MAX_PAYLOAD_LEN) {
        return 0;
    }

    memset(out_buf, 0, target_len);

    /* Byte dau danh dau day la goi lenh mo phong (khong phai cam bien) */
    out_buf[0] = PAYLOAD_TYPE_DEMO_CMD;

    size_t total_cmds = sizeof(DEMO_CMDS) / sizeof(DEMO_CMDS[0]);
    const char *cmd = DEMO_CMDS[seq_id % total_cmds];

    /* Ghi chuoi lenh tu byte [1], chừa 1 byte cuoi cho '\0' */
    snprintf((char *)&out_buf[1], target_len - 1, "CMD=%s", cmd);

    return target_len;
}
