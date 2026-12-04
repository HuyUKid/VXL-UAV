#ifndef PAYLOAD_SOURCE_H
#define PAYLOAD_SOURCE_H

#include <stdint.h>

/*
 * MODULE NGUON DU LIEU (tach rieng de de mo rong sau nay)
 *
 * Quy uoc chung cho Payload (16..128 byte):
 *   - Byte [0]      : Loai du lieu (PAYLOAD_TYPE_DEMO_CMD hoac PAYLOAD_TYPE_TILT_SENSOR)
 *   - Byte [1..L-1] : Noi dung du lieu (chuoi lenh mo phong, hoac roll/pitch/yaw sau nay)
 *
 * Sau nay khi mua module cam bien goc nghieng (vi du MPU6050):
 *   chi can them ham doc cam bien vao file nay, dat out_buf[0] = PAYLOAD_TYPE_TILT_SENSOR
 *   va ghi gia tri goc nghieng tu byte [1]. Cac file giao thuc/ESP-NOW KHONG can sua.
 */
uint8_t payload_build_demo(uint32_t seq_id, uint8_t target_len, uint8_t *out_buf);

#endif /* PAYLOAD_SOURCE_H */
