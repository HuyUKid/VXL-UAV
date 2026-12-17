#ifndef PAYLOAD_HANDLER_H
#define PAYLOAD_HANDLER_H

#include <stdint.h>

/*
 * MODULE XU LY DU LIEU UNG DUNG (tach rieng de de mo rong sau nay)
 *
 * Ham nay CHI duoc goi sau khi goi tin da vuot qua kiem tra khung & CRC-16
 * (va tu Giai doan 3 la sau khi da xac thuc & giai ma AES-128-GCM).
 *
 * Sau nay khi gan cam bien goc nghieng:
 *   chi can bo sung nhanh xu ly PAYLOAD_TYPE_TILT_SENSOR trong file nay.
 */
void payload_handler_init(void);
void payload_led_set_off(void);

void payload_handle_data(uint32_t session_id,
                         uint32_t seq_id,
                         const uint8_t *payload,
                         uint8_t payload_len,
                         int8_t rssi);

#endif /* PAYLOAD_HANDLER_H */
