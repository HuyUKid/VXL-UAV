#include "payload_handler.h"

#include <string.h>
#include "esp_log.h"
#include "proto_frame.h"

static const char *TAG = "UAV_DATA";

/*
 * Phan tich byte dau tien payload[0] de biet loai du lieu:
 *   - 0x01 (PAYLOAD_TYPE_DEMO_CMD)    : In chuoi lenh mo phong
 *   - 0x02 (PAYLOAD_TYPE_TILT_SENSOR) : Cho san de doc goc roll/pitch/yaw sau nay
 */
void payload_handle_data(uint32_t session_id,
                         uint32_t seq_id,
                         const uint8_t *payload,
                         uint8_t payload_len,
                         int8_t rssi)
{
    if (payload == NULL || payload_len < PROTO_MIN_PAYLOAD_LEN) {
        return;
    }

    uint8_t type = payload[0];

    if (type == PAYLOAD_TYPE_DEMO_CMD) {
        char cmd_text[PROTO_MAX_PAYLOAD_LEN];
        size_t text_len = payload_len - 1;
        memcpy(cmd_text, &payload[1], text_len);
        cmd_text[text_len] = '\0';

        ESP_LOGI(TAG, "CHAP NHAN | sess=%lu seq=%lu | payload=%u B | RSSI=%d dBm | \"%s\"",
                 (unsigned long)session_id,
                 (unsigned long)seq_id,
                 (unsigned int)payload_len,
                 (int)rssi,
                 cmd_text);
    } else if (type == PAYLOAD_TYPE_TILT_SENSOR) {
        /* Tuong lai: giai ma gia tri roll, pitch, yaw tu &payload[1] tai day */
        ESP_LOGI(TAG, "CHAP NHAN (TILT SENSOR) | sess=%lu seq=%lu | payload=%u B",
                 (unsigned long)session_id,
                 (unsigned long)seq_id,
                 (unsigned int)payload_len);
    } else {
        ESP_LOGW(TAG, "Loai payload chua ho tro: 0x%02X (seq=%lu)",
                 (unsigned int)type, (unsigned long)seq_id);
    }
}
