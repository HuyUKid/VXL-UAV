#include "payload_handler.h"

#include <string.h>
#include "driver/gpio.h"
#include "esp_log.h"
#include "proto_frame.h"

#define UAV_LED_GPIO GPIO_NUM_2

static const char *TAG = "UAV_DATA";
static uint32_t s_led_state = 0;
static uint32_t s_handled_cnt = 0;

void payload_handler_init(void)
{
    gpio_reset_pin(UAV_LED_GPIO);
    gpio_set_direction(UAV_LED_GPIO, GPIO_MODE_OUTPUT);
    gpio_set_level(UAV_LED_GPIO, 0);
}

void payload_led_set_off(void)
{
    s_led_state = 0;
    gpio_set_level(UAV_LED_GPIO, 0);
}

/*
 * Phan tich byte dau tien payload[0] de biet loai du lieu:
 *   - 0x01 (PAYLOAD_TYPE_DEMO_CMD)    : Dieu khien LED GPIO 2 & in lenh mo phong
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
        s_handled_cnt++;
        char cmd_text[PROTO_MAX_PAYLOAD_LEN];
        size_t text_len = payload_len - 1;
        memcpy(cmd_text, &payload[1], text_len);
        cmd_text[text_len] = '\0';

        if (strcmp(cmd_text, "CMD=LED_ON") == 0) {
            s_led_state = 1;
            gpio_set_level(UAV_LED_GPIO, 1);
        } else if (strcmp(cmd_text, "CMD=LED_OFF") == 0) {
            s_led_state = 0;
            gpio_set_level(UAV_LED_GPIO, 0);
        } else if (strcmp(cmd_text, "CMD=LED_BLINK") == 0) {
            s_led_state ^= 1U;
            gpio_set_level(UAV_LED_GPIO, (int)s_led_state);
        }

        if ((s_handled_cnt % 50U) == 1U) {
            ESP_LOGI(TAG, "CHAP NHAN | sess=%lu seq=%lu | payload=%u B | RSSI=%d dBm | \"%s\" | LED=%lu",
                     (unsigned long)session_id,
                     (unsigned long)seq_id,
                     (unsigned int)payload_len,
                     (int)rssi,
                     cmd_text,
                     (unsigned long)s_led_state);
        }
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
