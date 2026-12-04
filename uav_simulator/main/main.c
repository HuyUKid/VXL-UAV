#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_now.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "link_config.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "payload_handler.h"
#include "proto_crypto.h"
#include "proto_frame.h"

static const char *TAG = "UAV_CSV_AUDIT";

static const uint8_t GS_MAC[MAC_ADDR_LEN] = GS_MAC_ADDR;
static const uint8_t AES_KEY[PROTO_AES_KEY_LEN] = PROTO_AES_PSK_INIT;

typedef struct {
    uint8_t src_mac[MAC_ADDR_LEN];
    uint8_t data[MAX_PACKET_LEN];
    size_t len;
    int8_t rssi;
} rx_packet_t;

static QueueHandle_t g_rx_queue = NULL;

static uint16_t read_u16_le(const uint8_t *b)
{
    return (uint16_t)b[0] | ((uint16_t)b[1] << 8);
}

static uint32_t read_u32_le(const uint8_t *b)
{
    return (uint32_t)b[0] | ((uint32_t)b[1] << 8) | ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 24);
}

/* [HAM 1] Callback nhan ESP-NOW: copy nhanh vao Queue (64 goi) */
static void on_data_recv(const esp_now_recv_info_t *info, const uint8_t *data, int data_len)
{
    if (g_rx_queue == NULL || info == NULL || data == NULL) {
        return;
    }
    if (data_len <= 0 || data_len > MAX_PACKET_LEN) {
        return;
    }

    rx_packet_t pkt = {0};
    memcpy(pkt.src_mac, info->src_addr, MAC_ADDR_LEN);
    memcpy(pkt.data, data, (size_t)data_len);
    pkt.len = (size_t)data_len;
    pkt.rssi = (info->rx_ctrl != NULL) ? (int8_t)info->rx_ctrl->rssi : 0;

    xQueueSend(g_rx_queue, &pkt, 0);
}

/* [HAM 2] Doc va luu SessionID hop le gan nhat trong NVS cua UAV */
static uint32_t load_last_session_id(void)
{
    nvs_handle_t handle;
    uint32_t last_sess = 0;

    if (nvs_open("uav2_uav", NVS_READONLY, &handle) == ESP_OK) {
        if (nvs_get_u32(handle, "last_sess", &last_sess) != ESP_OK) {
            last_sess = 0;
        }
        nvs_close(handle);
    }
    return last_sess;
}

static void save_last_session_id(uint32_t session_id)
{
    nvs_handle_t handle;
    if (nvs_open("uav2_uav", NVS_READWRITE, &handle) == ESP_OK) {
        nvs_set_u32(handle, "last_sess", session_id);
        nvs_commit(handle);
        nvs_close(handle);
    }
}

/* [HAM 3] Khoi tao NVS, Wi-Fi STA (Channel 1), Queue (64 goi) va ESP-NOW */
static void init_wifi_and_espnow(void)
{
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);

    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_start());

    ESP_ERROR_CHECK(esp_wifi_set_channel(WIFI_CHANNEL, WIFI_SECOND_CHAN_NONE));
    ESP_ERROR_CHECK(esp_wifi_set_ps(WIFI_PS_NONE));

    g_rx_queue = xQueueCreate(64, sizeof(rx_packet_t));
    configASSERT(g_rx_queue != NULL);

    ESP_ERROR_CHECK(esp_now_init());
    ESP_ERROR_CHECK(esp_now_register_recv_cb(on_data_recv));

    esp_now_peer_info_t peer = {0};
    memcpy(peer.peer_addr, GS_MAC, MAC_ADDR_LEN);
    peer.channel = WIFI_CHANNEL;
    peer.ifidx = WIFI_IF_STA;
    peer.encrypt = false;
    ESP_ERROR_CHECK(esp_now_add_peer(&peer));
}

static const char *err_to_layer(proto_err_t err)
{
    switch (err) {
        case PROTO_OK:            return "L4_ACCEPTED";
        case PROTO_ERR_BAD_SOF:
        case PROTO_ERR_BAD_LENGTH:
        case PROTO_ERR_BAD_CRC:   return "L1_FRAME_CRC";
        case PROTO_ERR_REPLAY:    return "L2_REPLAY";
        case PROTO_ERR_AUTH_FAIL: return "L3_AES_GCM";
        default:                  return "L1_INVALID";
    }
}

/*
 * [HAM 4] Vong lap chinh: xu ly tung goi qua du 4 lop va in 1 dong CSV_RX chi tiet:
 *   rx_idx,sof_hex,session_id,seq_id,payload_len,frame_len,cipher4_hex,tag4_hex,
 *   crc16_hex,rssi_dbm,proc_us,uav_result,blocked_layer,replay_last_seq,cmd_preview
 */
void app_main(void)
{
    ESP_LOGI(TAG, "=== UAV SIMULATOR (ESP32) - GIAI DOAN 4 (CHI TIET TUNG FRAME CSV) ===");
    init_wifi_and_espnow();

    proto_replay_state_t replay_state = {
        .last_session_id = load_last_session_id(),
        .last_seq_id = 0
    };

    ESP_LOGI(TAG, "ESP-NOW san sang (Channel %d) | Last SessionID (NVS) = %lu",
             WIFI_CHANNEL, (unsigned long)replay_state.last_session_id);
    printf("CSV_RX_HEADER,rx_idx,sof_hex,session_id,seq_id,payload_len,frame_len,cipher4_hex,tag4_hex,crc16_hex,rssi_dbm,proc_us,uav_result,blocked_layer,replay_last_seq,cmd_preview\n");

    rx_packet_t pkt;
    proto_frame_t plain_frame;
    uint32_t rx_idx = 0;

    while (1) {
        if (xQueueReceive(g_rx_queue, &pkt, portMAX_DELAY) != pdTRUE) {
            continue;
        }
        if (memcmp(pkt.src_mac, GS_MAC, MAC_ADDR_LEN) != 0) {
            continue;
        }

        /* Trich xuat truong tho tren song de in log ke ca khi goi bi tu choi */
        uint8_t sof0 = (pkt.len >= 1) ? pkt.data[0] : 0;
        uint8_t sof1 = (pkt.len >= 2) ? pkt.data[1] : 0;
        uint32_t f_sess = (pkt.len >= 6) ? read_u32_le(&pkt.data[2]) : 0;
        uint32_t f_seq  = (pkt.len >= 10) ? read_u32_le(&pkt.data[6]) : 0;
        uint8_t f_plen  = (pkt.len >= 11) ? pkt.data[10] : 0;

        uint8_t c0 = 0, c1 = 0, c2 = 0, c3 = 0;
        if (pkt.len >= PROTO_HEADER_LEN + 4) {
            c0 = pkt.data[PROTO_HEADER_LEN + 0];
            c1 = pkt.data[PROTO_HEADER_LEN + 1];
            c2 = pkt.data[PROTO_HEADER_LEN + 2];
            c3 = pkt.data[PROTO_HEADER_LEN + 3];
        }

        uint8_t t0 = 0, t1 = 0, t2 = 0, t3 = 0;
        size_t tag_off = PROTO_HEADER_LEN + f_plen;
        if (f_plen >= PROTO_MIN_PAYLOAD_LEN && f_plen <= PROTO_MAX_PAYLOAD_LEN &&
            pkt.len >= tag_off + 4) {
            t0 = pkt.data[tag_off + 0];
            t1 = pkt.data[tag_off + 1];
            t2 = pkt.data[tag_off + 2];
            t3 = pkt.data[tag_off + 3];
        }
        uint16_t f_crc = (pkt.len >= 2) ? read_u16_le(&pkt.data[pkt.len - 2]) : 0;

        /* Do chinh xac thoi gian xu ly cua tung goi (us) — so sanh duoc L1 vs L2 vs L3! */
        bool is_new_session = false;
        int64_t t_start = esp_timer_get_time();
        proto_err_t err = proto_unpack_and_decrypt(AES_KEY,
                                                   pkt.data,
                                                   pkt.len,
                                                   &replay_state,
                                                   &plain_frame,
                                                   &is_new_session);
        int64_t proc_us = esp_timer_get_time() - t_start;

        if (err == PROTO_OK && is_new_session) {
            save_last_session_id(plain_frame.session_id);
            rx_idx = 0; /* Bat dau dem lai tu 1 cho luot kiem thu moi */
        }
        rx_idx++;

        char cmd_preview[24] = "-";
        if (err == PROTO_OK && plain_frame.payload_len > 1 && plain_frame.payload[0] == PAYLOAD_TYPE_DEMO_CMD) {
            size_t copy_n = plain_frame.payload_len - 1;
            if (copy_n >= sizeof(cmd_preview)) {
                copy_n = sizeof(cmd_preview) - 1;
            }
            memcpy(cmd_preview, &plain_frame.payload[1], copy_n);
            cmd_preview[copy_n] = '\0';
        }

        printf("CSV_RX,%lu,%02X%02X,%lu,%lu,%u,%u,%02X%02X%02X%02X,%02X%02X%02X%02X,0x%04X,%d,%lld,%s,%s,%lu,%s\n",
               (unsigned long)rx_idx,
               (unsigned int)sof0, (unsigned int)sof1,
               (unsigned long)f_sess,
               (unsigned long)f_seq,
               (unsigned int)f_plen,
               (unsigned int)pkt.len,
               (unsigned int)c0, (unsigned int)c1, (unsigned int)c2, (unsigned int)c3,
               (unsigned int)t0, (unsigned int)t1, (unsigned int)t2, (unsigned int)t3,
               (unsigned int)f_crc,
               (int)pkt.rssi,
               (long long)proc_us,
               proto_err_to_str(err),
               err_to_layer(err),
               (unsigned long)replay_state.last_seq_id,
               cmd_preview);
    }
}
