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

static const char *TAG = "UAV_UNIFIED_TEST";

static const uint8_t GS_MAC[MAC_ADDR_LEN] = GS_MAC_ADDR;
static const uint8_t AES_KEY[PROTO_AES_KEY_LEN] = PROTO_AES_PSK_INIT;

#define BENCH_MODE_RAW      0
#define BENCH_MODE_SECURE   1
#define RAW_MAGIC_0         0xCC
#define RAW_MAGIC_1         0x33
#define ECHO_MAGIC_0        0xBB
#define ECHO_MAGIC_1        0x66
#define BENCH_ECHO_LEN      14

typedef struct {
    uint8_t src_mac[MAC_ADDR_LEN];
    uint8_t data[MAX_PACKET_LEN];
    size_t  len;
    int8_t  rssi;
} rx_packet_t;

static QueueHandle_t g_rx_queue = NULL;

static uint32_t read_u32_le(const uint8_t *b)
{
    return (uint32_t)b[0] | ((uint32_t)b[1] << 8) | ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 24);
}

static void write_u32_le(uint8_t *b, uint32_t v)
{
    b[0] = (uint8_t)(v & 0xFF);
    b[1] = (uint8_t)((v >> 8) & 0xFF);
    b[2] = (uint8_t)((v >> 16) & 0xFF);
    b[3] = (uint8_t)((v >> 24) & 0xFF);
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
    pkt.len  = (size_t)data_len;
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

/* [HAM 3] Khoi tao NVS, Wi-Fi STA (Channel 1), Queue va ESP-NOW */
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
    peer.ifidx   = WIFI_IF_STA;
    peer.encrypt = false;
    ESP_ERROR_CHECK(esp_now_add_peer(&peer));
}

/* [HAM 4] Gui goi Echo 14 byte mang thoi gian xu ly UAV & ma ket qua kiem tra 4 lop */
static void send_bench_echo(uint8_t mode,
                            uint8_t payload_len,
                            uint32_t seq_id,
                            uint32_t uav_proc_us,
                            int8_t rssi_dbm,
                            uint8_t status_code)
{
    uint8_t echo[BENCH_ECHO_LEN];
    echo[0]  = ECHO_MAGIC_0;
    echo[1]  = ECHO_MAGIC_1;
    echo[2]  = mode;
    echo[3]  = payload_len;
    write_u32_le(&echo[4], seq_id);
    write_u32_le(&echo[8], uav_proc_us);
    echo[12] = (uint8_t)rssi_dbm;
    echo[13] = status_code;

    (void)esp_now_send(GS_MAC, echo, sizeof(echo));
}

void app_main(void)
{
    ESP_LOGI(TAG, "=== UAV SIMULATOR (ESP32) - BO KIEM THU HOP NHAT (HIEU NANG + BAO MAT) ===");
    init_wifi_and_espnow();

    proto_replay_state_t replay_state = {
        .last_session_id = load_last_session_id(),
        .last_seq_id     = 0
    };

    ESP_LOGI(TAG, "ESP-NOW san sang (Channel %d) | Last SessionID (NVS) = %lu",
             WIFI_CHANNEL, (unsigned long)replay_state.last_session_id);
    printf("CSV_UAV_HEADER,rx_idx,mode,seq_id,frame_len,uav_proc_us,rssi_dbm,status_code\n");

    rx_packet_t   pkt;
    proto_frame_t plain_frame;
    uint32_t      rx_idx = 0;
    uint32_t      secure_ok_cnt = 0;

    while (true) {
        if (xQueueReceive(g_rx_queue, &pkt, portMAX_DELAY) != pdTRUE) {
            continue;
        }
        if (memcmp(pkt.src_mac, GS_MAC, MAC_ADDR_LEN) != 0) {
            continue;
        }

        rx_idx++;

        /* Truong hop A: Goi Raw Baseline (0 B overhead bao mat) */
        if (pkt.len >= 7 && pkt.data[0] == RAW_MAGIC_0 && pkt.data[1] == RAW_MAGIC_1) {
            int64_t  t0      = esp_timer_get_time();
            uint32_t seq_id  = read_u32_le(&pkt.data[2]);
            uint8_t  plen    = pkt.data[6];
            int64_t  t1      = esp_timer_get_time();
            uint32_t proc_us = (uint32_t)(t1 - t0);

            send_bench_echo(BENCH_MODE_RAW, plen, seq_id, proc_us, pkt.rssi, (uint8_t)PROTO_OK);

            printf("CSV_UAV,%lu,0,%lu,%u,%lu,%d,0\n",
                   (unsigned long)rx_idx, (unsigned long)seq_id,
                   (unsigned int)pkt.len, (unsigned long)proc_us, (int)pkt.rssi);
            continue;
        }

        /* Truong hop B: Tat ca goi UAV-2 Secure & cac goi Tan cong / Loi -> qua du 4 lop */
        bool new_session = false;
        int64_t t0 = esp_timer_get_time();
        proto_err_t err = proto_unpack_and_decrypt(AES_KEY,
                                                   pkt.data, pkt.len,
                                                   &replay_state,
                                                   &plain_frame,
                                                   &new_session);
        int64_t t1 = esp_timer_get_time();
        uint32_t proc_us = (uint32_t)(t1 - t0);

        uint32_t echo_seq  = (err == PROTO_OK)
                             ? plain_frame.seq_id
                             : ((pkt.len >= 10) ? read_u32_le(&pkt.data[6]) : 0);
        uint8_t  echo_plen = (err == PROTO_OK)
                             ? plain_frame.payload_len
                             : ((pkt.len >= 11) ? pkt.data[10] : 0);

        /* Gui Echo NGAY lap tuc mang proc_us & ma ket qua err (OK / BAD_SOF / BAD_CRC / REPLAY / AUTH_FAIL) */
        send_bench_echo(BENCH_MODE_SECURE, echo_plen, echo_seq, proc_us, pkt.rssi, (uint8_t)err);

        if (err == PROTO_OK) {
            secure_ok_cnt++;
            if (new_session) {
                save_last_session_id(plain_frame.session_id);
            }
            if ((secure_ok_cnt % 100U) == 1U) {
                payload_handle_data(plain_frame.session_id,
                                    plain_frame.seq_id,
                                    plain_frame.payload,
                                    plain_frame.payload_len,
                                    pkt.rssi);
            }
        }

        printf("CSV_UAV,%lu,1,%lu,%u,%lu,%d,%u\n",
               (unsigned long)rx_idx, (unsigned long)echo_seq,
               (unsigned int)pkt.len, (unsigned long)proc_us,
               (int)pkt.rssi, (unsigned int)err);
    }
}
