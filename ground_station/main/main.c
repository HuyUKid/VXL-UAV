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
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "link_config.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "payload_source.h"
#include "proto_crypto.h"
#include "proto_frame.h"

static const char *TAG = "GS_STAGE5_BENCH";

static const uint8_t UAV_MAC[MAC_ADDR_LEN] = UAV_MAC_ADDR;
static const uint8_t AES_KEY[PROTO_AES_KEY_LEN] = PROTO_AES_PSK_INIT;

/* Che do do doi chung: 0 = Raw ESP-NOW (0 B overhead), 1 = UAV-2 Secure (29 B overhead) */
#define BENCH_MODE_RAW      0
#define BENCH_MODE_SECURE   1

/* Byte nhan dien cho goi Raw Baseline va goi Echo 14 byte do RTT */
#define RAW_MAGIC_0         0xCC
#define RAW_MAGIC_1         0x33
#define ECHO_MAGIC_0        0xBB
#define ECHO_MAGIC_1        0x66
#define BENCH_ECHO_LEN      14

#define PKTS_PER_GROUP      50
#define ECHO_TIMEOUT_MS     40   /* < 50 ms (chu ky cua 20 Hz) de khong troi nhip */
#define WARMUP_PKTS         3
#define GROUP_PAUSE_MS      400

typedef struct {
    int64_t  rx_ts_us;
    uint8_t  mode;
    uint8_t  payload_len;
    uint32_t seq_id;
    uint32_t uav_proc_us;
    int8_t   uav_rssi_dbm;
    int8_t   gs_rssi_dbm;
    uint8_t  uav_status;
} echo_rx_t;

typedef struct {
    uint8_t     mode;
    uint16_t    rate_hz;
    uint8_t     payload_len;
} bench_group_t;

/* 16 nhom do = 800 goi thuc te:
 * - Nhom 1..4  : RAW_BASELINE @ 10 Hz (16, 32, 64, 128 B) -> moc doi chung Overhead
 * - Nhom 5..8  : UAV2_SECURE  @  5 Hz (16, 32, 64, 128 B) -> muc toi thieu >= 5 Hz
 * - Nhom 9..12 : UAV2_SECURE  @ 10 Hz (16, 32, 64, 128 B) -> so A/B truc tiep voi Raw
 * - Nhom 13..16: UAV2_SECURE  @ 20 Hz (16, 32, 64, 128 B) -> tan suat cao 4x spec
 */
static const bench_group_t BENCH_GROUPS[] = {
    { BENCH_MODE_RAW,    10,  16 },
    { BENCH_MODE_RAW,    10,  32 },
    { BENCH_MODE_RAW,    10,  64 },
    { BENCH_MODE_RAW,    10, 128 },

    { BENCH_MODE_SECURE,  5,  16 },
    { BENCH_MODE_SECURE,  5,  32 },
    { BENCH_MODE_SECURE,  5,  64 },
    { BENCH_MODE_SECURE,  5, 128 },

    { BENCH_MODE_SECURE, 10,  16 },
    { BENCH_MODE_SECURE, 10,  32 },
    { BENCH_MODE_SECURE, 10,  64 },
    { BENCH_MODE_SECURE, 10, 128 },

    { BENCH_MODE_SECURE, 20,  16 },
    { BENCH_MODE_SECURE, 20,  32 },
    { BENCH_MODE_SECURE, 20,  64 },
    { BENCH_MODE_SECURE, 20, 128 },
};
#define BENCH_GROUP_COUNT (sizeof(BENCH_GROUPS) / sizeof(BENCH_GROUPS[0]))

static SemaphoreHandle_t g_tx_done_sem = NULL;
static volatile bool     g_tx_send_ok  = false;
static QueueHandle_t     g_echo_queue  = NULL;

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

/* [HAM 1] Callback bao ket qua gui ESP-NOW */
static void on_data_sent(const uint8_t *mac_addr, esp_now_send_status_t status)
{
    (void)mac_addr;
    g_tx_send_ok = (status == ESP_NOW_SEND_SUCCESS);
    if (g_tx_done_sem != NULL) {
        xSemaphoreGive(g_tx_done_sem);
    }
}

/* [HAM 2] Callback nhan goi Echo 14 byte tu UAV: chot moc thoi gian ngay tai callback de do RTT chinh xac */
static void on_data_recv(const esp_now_recv_info_t *info, const uint8_t *data, int data_len)
{
    int64_t now_us = esp_timer_get_time();

    if (g_echo_queue == NULL || info == NULL || data == NULL) {
        return;
    }
    if (data_len != BENCH_ECHO_LEN) {
        return;
    }
    if (memcmp(info->src_addr, UAV_MAC, MAC_ADDR_LEN) != 0) {
        return;
    }
    if (data[0] != ECHO_MAGIC_0 || data[1] != ECHO_MAGIC_1) {
        return;
    }

    echo_rx_t echo = {
        .rx_ts_us     = now_us,
        .mode         = data[2],
        .payload_len  = data[3],
        .seq_id       = read_u32_le(&data[4]),
        .uav_proc_us  = read_u32_le(&data[8]),
        .uav_rssi_dbm = (int8_t)data[12],
        .gs_rssi_dbm  = (info->rx_ctrl != NULL) ? (int8_t)info->rx_ctrl->rssi : 0,
        .uav_status   = data[13],
    };

    xQueueSend(g_echo_queue, &echo, 0);
}

/* [HAM 3] Doc va tang SessionID trong NVS moi lan khoi dong Ground Station */
static uint32_t load_and_increment_session_id(void)
{
    nvs_handle_t handle;
    uint32_t session_id = 0;

    ESP_ERROR_CHECK(nvs_open("uav2_gs", NVS_READWRITE, &handle));
    esp_err_t err = nvs_get_u32(handle, "sess_id", &session_id);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        session_id = 0;
    } else {
        ESP_ERROR_CHECK(err);
    }

    session_id++;
    ESP_ERROR_CHECK(nvs_set_u32(handle, "sess_id", session_id));
    ESP_ERROR_CHECK(nvs_commit(handle));
    nvs_close(handle);
    return session_id;
}

/* [HAM 4] Khoi tao NVS, Wi-Fi STA (Channel 1) va ESP-NOW 2 chieu (gui lenh + nhan echo) */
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

    g_tx_done_sem = xSemaphoreCreateBinary();
    g_echo_queue  = xQueueCreate(8, sizeof(echo_rx_t));
    configASSERT(g_tx_done_sem != NULL && g_echo_queue != NULL);

    ESP_ERROR_CHECK(esp_now_init());
    ESP_ERROR_CHECK(esp_now_register_send_cb(on_data_sent));
    ESP_ERROR_CHECK(esp_now_register_recv_cb(on_data_recv));

    esp_now_peer_info_t peer = {0};
    memcpy(peer.peer_addr, UAV_MAC, MAC_ADDR_LEN);
    peer.channel = WIFI_CHANNEL;
    peer.ifidx   = WIFI_IF_STA;
    peer.encrypt = false;
    ESP_ERROR_CHECK(esp_now_add_peer(&peer));
}

/* [HAM 5] Gui 1 goi (Raw hoac Secure) va cho nhan Echo 14 byte de do RTT */
static void run_single_packet(uint32_t session_id,
                              uint8_t mode,
                              uint32_t seq_id,
                              uint8_t payload_len,
                              bool *out_tx_ok,
                              bool *out_echo_ok,
                              size_t *out_frame_len,
                              int64_t *out_enc_us,
                              echo_rx_t *out_echo,
                              int64_t *out_rtt_us)
{
    uint8_t plain_buf[PROTO_MAX_PAYLOAD_LEN];
    uint8_t tx_buf[PROTO_MAX_FRAME_LEN];
    size_t  tx_len = 0;

    /* Dung cung 1 nguon tao payload de giu kien truc tach lop */
    payload_build_demo(seq_id, payload_len, plain_buf);

    /* Xa sach cac goi echo cu (neu co) truoc khi bat dau do */
    xQueueReset(g_echo_queue);
    xSemaphoreTake(g_tx_done_sem, 0);
    g_tx_send_ok = false;

    int64_t t_start = esp_timer_get_time();

    if (mode == BENCH_MODE_RAW) {
        /* Goi Raw Baseline: tong do dai dung bang payload_len (0 B overhead bao mat) */
        memcpy(tx_buf, plain_buf, payload_len);
        tx_buf[0] = RAW_MAGIC_0;
        tx_buf[1] = RAW_MAGIC_1;
        write_u32_le(&tx_buf[2], seq_id);
        tx_buf[6] = payload_len;
        tx_len = payload_len;
    } else {
        proto_err_t err = proto_encrypt_and_pack(AES_KEY, session_id, seq_id,
                                                 plain_buf, payload_len,
                                                 tx_buf, sizeof(tx_buf), &tx_len);
        if (err != PROTO_OK) {
            *out_tx_ok   = false;
            *out_echo_ok = false;
            *out_frame_len = 0;
            *out_enc_us  = 0;
            *out_rtt_us  = 0;
            return;
        }
    }

    int64_t t_after_enc = esp_timer_get_time();
    *out_enc_us    = t_after_enc - t_start;
    *out_frame_len = tx_len;

    bool tx_ok = false;
    if (esp_now_send(UAV_MAC, tx_buf, tx_len) == ESP_OK) {
        if (xSemaphoreTake(g_tx_done_sem, pdMS_TO_TICKS(30)) == pdTRUE) {
            tx_ok = g_tx_send_ok;
        }
    }
    *out_tx_ok = tx_ok;

    /* Cho goi echo khop (mode, seq_id) trong toi da ECHO_TIMEOUT_MS */
    bool echo_ok = false;
    int64_t deadline_us = t_start + ((int64_t)ECHO_TIMEOUT_MS * 1000LL);
    echo_rx_t rx = {0};

    while (true) {
        int64_t remain_us = deadline_us - esp_timer_get_time();
        if (remain_us <= 0) {
            break;
        }
        TickType_t wait_ticks = pdMS_TO_TICKS((uint32_t)((remain_us + 999) / 1000));
        if (wait_ticks == 0) {
            wait_ticks = 1;
        }
        if (xQueueReceive(g_echo_queue, &rx, wait_ticks) == pdTRUE) {
            if (rx.mode == mode && rx.seq_id == seq_id) {
                echo_ok = true;
                break;
            }
        } else {
            break;
        }
    }

    *out_echo_ok = echo_ok;
    if (echo_ok) {
        *out_echo   = rx;
        *out_rtt_us = rx.rx_ts_us - t_start;
    } else {
        memset(out_echo, 0, sizeof(*out_echo));
        *out_rtt_us = 0;
    }
}

void app_main(void)
{
    ESP_LOGI(TAG, "=== GROUND STATION (ESP32-S3) - GIAI DOAN 5 (DO HIEU NANG & OVERHEAD) ===");
    init_wifi_and_espnow();

    uint32_t session_id = load_and_increment_session_id();
    uint32_t secure_seq = 0;
    uint32_t raw_seq    = 0;
    uint32_t pkt_idx    = 0;

    ESP_LOGI(TAG, "Channel=%d | SessionID=%lu | 16 nhom x %d goi = %d goi",
             WIFI_CHANNEL, (unsigned long)session_id,
             PKTS_PER_GROUP, (int)(BENCH_GROUP_COUNT * PKTS_PER_GROUP));

    /* Cho 2.5 giay de UAV khoi dong xong va may tinh bat dau ghi log */
    vTaskDelay(pdMS_TO_TICKS(2500));

    /* Gui 3 goi warm-up (khong ghi CSV) de UAV luu SessionID moi vao NVS va on dinh Wi-Fi PHY */
    ESP_LOGI(TAG, "Gui %d goi warm-up de dong bo phien NVS va on dinh song...", WARMUP_PKTS);
    for (int w = 0; w < WARMUP_PKTS; w++) {
        bool tx_ok = false, echo_ok = false;
        size_t flen = 0;
        int64_t enc_us = 0, rtt_us = 0;
        echo_rx_t echo = {0};
        secure_seq++;
        run_single_packet(session_id, BENCH_MODE_SECURE, secure_seq, 16,
                          &tx_ok, &echo_ok, &flen, &enc_us, &echo, &rtt_us);
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    vTaskDelay(pdMS_TO_TICKS(300));

    printf("CSV_BENCH_HEADER,pkt_idx,group_id,mode,target_hz,payload_len,frame_len,overhead_bytes,overhead_pct,seq_id,tx_ok,echo_ok,enc_us,uav_proc_us,rtt_us,uav_rssi_dbm,gs_rssi_dbm\n");
    printf("CSV_GROUP_HEADER,group_id,mode,target_hz,actual_hz,payload_len,frame_len,overhead_bytes,sent_pkts,tx_ok_pkts,echo_ok_pkts,echo_loss_pct\n");

    for (size_t g = 0; g < BENCH_GROUP_COUNT; g++) {
        const bench_group_t *grp = &BENCH_GROUPS[g];
        const char *mode_str = (grp->mode == BENCH_MODE_RAW) ? "RAW_BASELINE" : "UAV2_SECURE";
        uint32_t period_ms   = 1000U / grp->rate_hz;
        uint32_t overhead_b  = (grp->mode == BENCH_MODE_RAW) ? 0U : PROTO_OVERHEAD_LEN;
        size_t   expected_fl = grp->payload_len + overhead_b;
        double   overhead_pc = (100.0 * (double)overhead_b) / (double)expected_fl;

        uint32_t tx_ok_cnt   = 0;
        uint32_t echo_ok_cnt = 0;

        TickType_t last_wake = xTaskGetTickCount();
        int64_t grp_start_us = esp_timer_get_time();
        int64_t grp_last_tx_us = grp_start_us;

        for (int i = 0; i < PKTS_PER_GROUP; i++) {
            if (i > 0) {
                vTaskDelayUntil(&last_wake, pdMS_TO_TICKS(period_ms));
            }
            grp_last_tx_us = esp_timer_get_time();

            uint32_t seq_id = (grp->mode == BENCH_MODE_RAW) ? (++raw_seq) : (++secure_seq);
            pkt_idx++;

            bool tx_ok = false, echo_ok = false;
            size_t flen = 0;
            int64_t enc_us = 0, rtt_us = 0;
            echo_rx_t echo = {0};

            run_single_packet(session_id, grp->mode, seq_id, grp->payload_len,
                              &tx_ok, &echo_ok, &flen, &enc_us, &echo, &rtt_us);

            if (tx_ok) {
                tx_ok_cnt++;
            }
            if (echo_ok) {
                echo_ok_cnt++;
            }

            printf("CSV_BENCH,%lu,%u,%s,%u,%u,%u,%lu,%.2f,%lu,%d,%d,%lld,%lu,%lld,%d,%d\n",
                   (unsigned long)pkt_idx,
                   (unsigned int)(g + 1),
                   mode_str,
                   (unsigned int)grp->rate_hz,
                   (unsigned int)grp->payload_len,
                   (unsigned int)flen,
                   (unsigned long)overhead_b,
                   overhead_pc,
                   (unsigned long)seq_id,
                   tx_ok ? 1 : 0,
                   echo_ok ? 1 : 0,
                   (long long)enc_us,
                   (unsigned long)echo.uav_proc_us,
                   (long long)rtt_us,
                   (int)echo.uav_rssi_dbm,
                   (int)echo.gs_rssi_dbm);
        }

        double elapsed_s = (double)(grp_last_tx_us - grp_start_us) / 1000000.0;
        double actual_hz = (elapsed_s > 0.0) ? ((double)(PKTS_PER_GROUP - 1) / elapsed_s) : 0.0;
        double loss_pct  = 100.0 * (double)(PKTS_PER_GROUP - echo_ok_cnt) / (double)PKTS_PER_GROUP;

        printf("CSV_GROUP,%u,%s,%u,%.2f,%u,%u,%lu,%d,%lu,%lu,%.2f\n",
               (unsigned int)(g + 1),
               mode_str,
               (unsigned int)grp->rate_hz,
               actual_hz,
               (unsigned int)grp->payload_len,
               (unsigned int)expected_fl,
               (unsigned long)overhead_b,
               PKTS_PER_GROUP,
               (unsigned long)tx_ok_cnt,
               (unsigned long)echo_ok_cnt,
               loss_pct);

        vTaskDelay(pdMS_TO_TICKS(GROUP_PAUSE_MS));
    }

    printf("=== STAGE5_BENCH_DONE (TOTAL=%lu) ===\n", (unsigned long)pkt_idx);
    ESP_LOGI(TAG, "HOAN TAT GIAI DOAN 5 (%lu goi). Nhan nut Reset neu muon do lai.", (unsigned long)pkt_idx);
}
