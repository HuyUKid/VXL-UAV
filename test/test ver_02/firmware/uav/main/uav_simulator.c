#include <stdint.h>
#include "esp_err.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "nvs_flash.h"
#include "esp_netif.h"
#include "esp_event.h"
#include "esp_wifi.h"
#include "esp_now.h"
#include "esp_timer.h"
#include "uav_link.h"
#include "link_key.local.h"

#ifdef UAV_RAM_PROFILE
#include "ram_probe.h"
#endif

#define WIFI_CHANNEL 1

void app_main(void)
{
    uint8_t mac[6];

    ESP_ERROR_CHECK(esp_read_mac(mac, ESP_MAC_WIFI_STA));
    ESP_LOGI("UAV", "UAV_MAC: " MACSTR, MAC2STR(mac));
    ESP_ERROR_CHECK(nvs_flash_init());

#ifdef UAV_RAM_PROFILE
    ram_probe_checkpoint("BEFORE_WIFI");
#endif
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());

    wifi_init_config_t wifi_cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&wifi_cfg));
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_start());
    
    ESP_ERROR_CHECK(esp_wifi_set_channel(WIFI_CHANNEL, WIFI_SECOND_CHAN_NONE));
    ESP_ERROR_CHECK(esp_wifi_set_ps(WIFI_PS_NONE));
    ESP_ERROR_CHECK(esp_now_init());
    ESP_LOGI("UAV", "ESPNOW_READY: channel=%d", WIFI_CHANNEL);

    esp_now_peer_info_t gs = {
        .peer_addr = {0x68, 0xEE, 0x8F, 0x4C, 0x57, 0x94},
        .channel = WIFI_CHANNEL,
        .ifidx = WIFI_IF_STA,
        .encrypt = false,
    };

    ESP_ERROR_CHECK(esp_now_add_peer(&gs));

    uav_link_init();
#ifdef UAV_RAM_PROFILE
    ram_probe_checkpoint("LINK_READY");
    bool first_echo = true;
#endif
    ESP_LOGI("UAV", "RX_READY");

    uav_packet_t packet;

    while (1) {
        if (!uav_link_receive(&packet)) {
            continue;
        }

        received_frame_t frame;
        int64_t decrypt_us;
        int64_t parse_start_us = esp_timer_get_time();

        frame_status_t status = parse_frame(
            packet.bytes, packet.len, link_key, &frame, &decrypt_us);

        int64_t parse_us = esp_timer_get_time() - parse_start_us;

        switch (status) {
        case FRAME_OK:
            break;

        case FRAME_BAD_LENGTH:
            ESP_LOGW("UAV", "FRAME_BAD_LENGTH");
            continue;

        case FRAME_BAD_HEADER:
            ESP_LOGW("UAV", "FRAME_BAD_HEADER");
            continue;

        case FRAME_BAD_CRC:
            ESP_LOGW("UAV", "FRAME_BAD_CRC");
            continue;

        case FRAME_GCM_FAILED:
            ESP_LOGW("UAV", "FRAME_GCM_FAILED");
            continue;
        }

        int64_t echo_start_us = esp_timer_get_time();
        esp_err_t err = uav_link_send_echo(gs.peer_addr, frame.seq);
        int64_t echo_call_us = esp_timer_get_time() - echo_start_us;
#ifdef UAV_RAM_PROFILE
        if (first_echo && err == ESP_OK) {
            ram_probe_checkpoint("AFTER_FIRST_ECHO");
            first_echo = false;
        }
#endif

        if (packet.rssi_dbm != INT8_MIN) {
            ESP_LOGI("UAV", "LINK SESSION %lu SEQ #%lu | RSSI %d dBm",
                    (unsigned long)frame.session_id, (unsigned long)frame.seq,
                    (int)packet.rssi_dbm);
        }

        if (frame.payload_len == PROTO_PAYLOAD_SIZE) {
            ESP_LOGI("UAV",
                    "SESSION %lu | SEQ #%lu | PAYLOAD: %02X %02X %02X %02X",
                    (unsigned long)frame.session_id, (unsigned long)frame.seq,
                    (unsigned int)frame.payload[0], (unsigned int)frame.payload[1],
                    (unsigned int)frame.payload[2], (unsigned int)frame.payload[3]);
        }

        ESP_LOGI("UAV",
                "TIMING SESSION %lu SEQ #%lu | FRAME %zu B | OUTPUT %u B | "
                "QUEUE %lld us | PARSE %lld us | DEC %lld us | ECHO_CALL %lld us",
                (unsigned long)frame.session_id, (unsigned long)frame.seq,
                packet.len, (unsigned int)frame.payload_len,
                (long long)(parse_start_us - packet.arrival_us),
                (long long)parse_us, (long long)decrypt_us,
                (long long)echo_call_us);

        ESP_LOGI("UAV", "ECHO: #%lu: %s",
                (unsigned long)frame.seq, esp_err_to_name(err));
    }
}
