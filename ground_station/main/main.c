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

static const char *TAG = "GS_UNIFIED_TEST";

static const uint8_t UAV_MAC[MAC_ADDR_LEN] = UAV_MAC_ADDR;
static const uint8_t AES_KEY[PROTO_AES_KEY_LEN] = PROTO_AES_PSK_INIT;

#define BENCH_MODE_RAW      0
#define BENCH_MODE_SECURE   1
#define RAW_MAGIC_0         0xCC
#define RAW_MAGIC_1         0x33
#define ECHO_MAGIC_0        0xBB
#define ECHO_MAGIC_1        0x66
#define BENCH_ECHO_LEN      14

#define PKTS_PER_PERF_GRP   50
#define ECHO_TIMEOUT_MS     40
#define WARMUP_PKTS         3
#define GROUP_PAUSE_MS      350
#define ATTACK_GAP_MS       40

static const uint8_t TEST_SIZES[] = { 16, 32, 64, 128 };
#define TEST_SIZE_COUNT (sizeof(TEST_SIZES) / sizeof(TEST_SIZES[0]))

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
    uint8_t  mode;
    uint16_t rate_hz;
    uint8_t  payload_len;
} perf_group_t;

static const perf_group_t PERF_GROUPS[] = {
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
#define PERF_GROUP_COUNT (sizeof(PERF_GROUPS) / sizeof(PERF_GROUPS[0]))

#define REPLAY_HIST_SIZE 5
typedef struct {
    uint8_t buf[PROTO_MAX_FRAME_LEN];
    size_t  len;
} saved_frame_t;

static saved_frame_t     s_hist[REPLAY_HIST_SIZE];
static size_t            s_hist_count  = 0;
static uint32_t          s_pkt_idx     = 0;
static SemaphoreHandle_t g_tx_done_sem = NULL;
static volatile bool     g_tx_send_ok  = false;
static QueueHandle_t     g_echo_queue  = NULL;

static uint16_t read_u16_le(const uint8_t *b)
{
    return (uint16_t)b[0] | ((uint16_t)b[1] << 8);
}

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

static void update_valid_crc(uint8_t *buf, size_t frame_len)
{
    size_t crc_off = frame_len - PROTO_CRC_LEN;
    uint16_t crc = proto_crc16_ccitt(buf, crc_off);
    buf[crc_off]     = (uint8_t)(crc & 0xFF);
    buf[crc_off + 1] = (uint8_t)((crc >> 8) & 0xFF);
}

static const char *status_code_to_str(uint8_t code)
{
    switch ((proto_err_t)code) {
        case PROTO_OK:             return "OK";
        case PROTO_ERR_BAD_SOF:    return "BAD_SOF";
        case PROTO_ERR_BAD_LENGTH: return "BAD_LENGTH";
        case PROTO_ERR_BAD_CRC:    return "CRC_ERROR";
        case PROTO_ERR_REPLAY:     return "REPLAY";
        case PROTO_ERR_AUTH_FAIL:  return "AUTH_FAILED";
        default:                   return "INVALID";
    }
}

static const char *status_to_layer(uint8_t mode, uint8_t code)
{
    if (mode == BENCH_MODE_RAW) {
        return (code == PROTO_OK) ? "RAW_OK" : "LOST";
    }
    switch ((proto_err_t)code) {
        case PROTO_OK:             return "L4_ACCEPTED";
        case PROTO_ERR_BAD_SOF:
        case PROTO_ERR_BAD_LENGTH:
        case PROTO_ERR_BAD_CRC:    return "L1_FRAME_CRC";
        case PROTO_ERR_REPLAY:     return "L2_REPLAY";
        case PROTO_ERR_AUTH_FAIL:  return "L3_AES_GCM";
        default:                   return "L1_INVALID";
    }
}

static void save_valid_frame_history(const uint8_t *buf, size_t len)
{
    if (len > PROTO_MAX_FRAME_LEN) {
        return;
    }
    if (s_hist_count < REPLAY_HIST_SIZE) {
        memcpy(s_hist[s_hist_count].buf, buf, len);
        s_hist[s_hist_count].len = len;
        s_hist_count++;
    } else {
        for (size_t i = 0; i + 1 < REPLAY_HIST_SIZE; i++) {
            s_hist[i] = s_hist[i + 1];
        }
        memcpy(s_hist[REPLAY_HIST_SIZE - 1].buf, buf, len);
        s_hist[REPLAY_HIST_SIZE - 1].len = len;
    }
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

/* [HAM 2] Callback nhan Echo 14 byte tu UAV: chot moc thoi gian ngay tai callback */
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

/* [HAM 3] Doc va tang SessionID trong NVS moi lan khoi dong */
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

/* [HAM 4] Khoi tao NVS, Wi-Fi STA (Channel 1) va ESP-NOW 2 chieu */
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

/*
 * [HAM 5] Gui 1 khung (bat ky: Raw, Secure hop le, hay Attack/Fault), cho Echo tu UAV
 * va in 1 dong CSV_ROW day du: thanh phan frame + kieu tan cong + tieu chi danh gia.
 */
static bool send_frame_and_log(const char *test_group,
                               const char *case_type,
                               uint16_t rate_hz,
                               uint8_t mode,
                               const uint8_t *buf,
                               size_t len,
                               int64_t t_start_us,
                               int64_t enc_us,
                               proto_err_t expected_err,
                               bool strict_seq_match,
                               bool log_csv)
{
    /* Trich tung thanh phan thuc te cua khung tren song */
    char sof_hex[8]    = "--";
    char cipher_hex[12] = "-";
    char tag_hex[12]   = "-";
    char crc_hex[8]    = "-";
    uint32_t wire_sess = 0;
    uint32_t wire_seq  = 0;
    uint8_t  wire_plen = 0;

    if (len >= 2) {
        snprintf(sof_hex, sizeof(sof_hex), "%02X%02X", buf[0], buf[1]);
    }

    if (mode == BENCH_MODE_RAW) {
        if (len >= 6) {
            wire_seq = read_u32_le(&buf[2]);
        }
        if (len >= 7) {
            wire_plen = buf[6];
        }
        if (len >= 11) {
            snprintf(cipher_hex, sizeof(cipher_hex), "%02X%02X%02X%02X",
                     buf[7], buf[8], buf[9], buf[10]);
        }
    } else {
        if (len >= 6) {
            wire_sess = read_u32_le(&buf[2]);
        }
        if (len >= 10) {
            wire_seq = read_u32_le(&buf[6]);
        }
        if (len >= 11) {
            wire_plen = buf[10];
        }
        if (len >= 15) {
            snprintf(cipher_hex, sizeof(cipher_hex), "%02X%02X%02X%02X",
                     buf[11], buf[12], buf[13], buf[14]);
        }
        if (wire_plen >= PROTO_MIN_PAYLOAD_LEN && wire_plen <= PROTO_MAX_PAYLOAD_LEN &&
            len >= (size_t)(PROTO_HEADER_LEN + wire_plen + PROTO_TAG_LEN)) {
            size_t tag_off = PROTO_HEADER_LEN + wire_plen;
            snprintf(tag_hex, sizeof(tag_hex), "%02X%02X%02X%02X",
                     buf[tag_off], buf[tag_off + 1], buf[tag_off + 2], buf[tag_off + 3]);
        }
        if (len >= 4) {
            uint16_t c = read_u16_le(&buf[len - 2]);
            snprintf(crc_hex, sizeof(crc_hex), "%04X", c);
        }
    }

    xQueueReset(g_echo_queue);
    xSemaphoreTake(g_tx_done_sem, 0);
    g_tx_send_ok = false;

    if (esp_now_send(UAV_MAC, buf, len) == ESP_OK) {
        (void)xSemaphoreTake(g_tx_done_sem, pdMS_TO_TICKS(30));
    }

    bool echo_ok = false;
    echo_rx_t rx = {0};
    int64_t deadline_us = t_start_us + ((int64_t)ECHO_TIMEOUT_MS * 1000LL);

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
            if (strict_seq_match) {
                if (rx.mode == mode && rx.seq_id == wire_seq) {
                    echo_ok = true;
                    break;
                }
            } else {
                if (rx.mode == mode) {
                    echo_ok = true;
                    break;
                }
            }
        } else {
            break;
        }
    }

    if (!log_csv) {
        return echo_ok;
    }

    s_pkt_idx++;
    uint32_t oh_b  = (mode == BENCH_MODE_RAW) ? 0U : PROTO_OVERHEAD_LEN;
    double   oh_pc = (len > 0 && mode != BENCH_MODE_RAW)
                     ? ((100.0 * (double)oh_b) / (double)len)
                     : 0.0;
    if (oh_pc > 100.0) {
        oh_pc = 100.0;
    }

    const char *exp_str   = status_code_to_str((uint8_t)expected_err);
    const char *uav_str   = echo_ok ? status_code_to_str(rx.uav_status) : "LOST";
    const char *layer_str = echo_ok ? status_to_layer(mode, rx.uav_status) : "LOST";
    int pass_flag         = (echo_ok && rx.uav_status == (uint8_t)expected_err) ? 1 : 0;
    double rtt_ms         = echo_ok ? ((double)(rx.rx_ts_us - t_start_us) / 1000.0) : 0.0;

    printf("CSV_ROW,%lu,%s,%s,%u,%s,%lu,%lu,%u,%s,%s,%s,%u,%lu,%.2f,%lld,%lu,%.3f,%d,%s,%s,%s,%d,%d\n",
           (unsigned long)s_pkt_idx,
           test_group,
           case_type,
           (unsigned int)rate_hz,
           sof_hex,
           (unsigned long)wire_sess,
           (unsigned long)wire_seq,
           (unsigned int)wire_plen,
           cipher_hex,
           tag_hex,
           crc_hex,
           (unsigned int)len,
           (unsigned long)oh_b,
           oh_pc,
           (long long)enc_us,
           (unsigned long)(echo_ok ? rx.uav_proc_us : 0),
           rtt_ms,
           (int)(echo_ok ? rx.uav_rssi_dbm : 0),
           exp_str,
           uav_str,
           layer_str,
           pass_flag,
           echo_ok ? 1 : 0);

    return echo_ok;
}

/* [HAM 6] Helper tao va gui 1 goi VALID_CMD sach (luu vao lich su Replay) */
static bool send_valid_secure_cmd(const char *test_group,
                                  uint16_t rate_hz,
                                  uint32_t session_id,
                                  uint32_t *io_seq,
                                  uint8_t payload_len,
                                  bool save_hist,
                                  bool log_csv)
{
    uint8_t plain[PROTO_MAX_PAYLOAD_LEN];
    uint8_t frame[PROTO_MAX_FRAME_LEN];
    size_t  flen = 0;

    (*io_seq)++;
    payload_build_demo(*io_seq, payload_len, plain);

    int64_t t0 = esp_timer_get_time();
    proto_err_t err = proto_encrypt_and_pack(AES_KEY, session_id, *io_seq,
                                             plain, payload_len,
                                             frame, sizeof(frame), &flen);
    int64_t t1 = esp_timer_get_time();
    if (err != PROTO_OK) {
        return false;
    }

    if (save_hist) {
        save_valid_frame_history(frame, flen);
    }

    return send_frame_and_log(test_group, "VALID_CMD", rate_hz, BENCH_MODE_SECURE,
                              frame, flen, t0, t1 - t0, PROTO_OK, true, log_csv);
}

void app_main(void)
{
    ESP_LOGI(TAG, "=== GROUND STATION (ESP32-S3) - BO KIEM THU HOP NHAT (HIEU NANG + OVERHEAD + BAO MAT) ===");
    init_wifi_and_espnow();

    uint32_t session_id = load_and_increment_session_id();
    uint32_t secure_seq = 0;
    uint32_t raw_seq    = 0;

    ESP_LOGI(TAG, "Channel=%d | SessionID=%lu | 800 goi Hieu nang + 396 goi Bao mat = 1196 goi",
             WIFI_CHANNEL, (unsigned long)session_id);

    vTaskDelay(pdMS_TO_TICKS(2500));

    /* 3 goi warm-up dong bo NVS SessionID va Wi-Fi PHY */
    for (int w = 0; w < WARMUP_PKTS; w++) {
        send_valid_secure_cmd("WARMUP", 10, session_id, &secure_seq, 16, false, false);
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    vTaskDelay(pdMS_TO_TICKS(300));

    printf("CSV_UNIFIED_HEADER,pkt_idx,test_group,case_type,rate_hz,sof_hex,session_id,seq_id,payload_len,cipher_hex,tag_hex,crc16_hex,frame_len,overhead_b,overhead_pct,enc_us,dec_us,rtt_ms,rssi_dbm,expected_result,uav_result,blocked_layer,pass,echo_ok\n");

    /* ===================================================================== */
    /* PHAN 1: DO HIEU NANG & OVERHEAD (800 GOI: RAW 10Hz + SECURE 5/10/20Hz)*/
    /* ===================================================================== */
    for (size_t g = 0; g < PERF_GROUP_COUNT; g++) {
        const perf_group_t *grp = &PERF_GROUPS[g];
        uint32_t period_ms = 1000U / grp->rate_hz;
        const char *tgrp   = (grp->mode == BENCH_MODE_RAW) ? "PERF_RAW" : "PERF_SECURE";
        uint32_t ok_cnt    = 0;

        TickType_t last_wake = xTaskGetTickCount();
        int64_t grp_t0 = esp_timer_get_time();
        int64_t grp_t1 = grp_t0;

        for (int i = 0; i < PKTS_PER_PERF_GRP; i++) {
            if (i > 0) {
                vTaskDelayUntil(&last_wake, pdMS_TO_TICKS(period_ms));
            }
            grp_t1 = esp_timer_get_time();

            bool ok = false;
            if (grp->mode == BENCH_MODE_RAW) {
                uint8_t plain[PROTO_MAX_PAYLOAD_LEN];
                uint8_t raw_buf[PROTO_MAX_PAYLOAD_LEN];
                raw_seq++;
                payload_build_demo(raw_seq, grp->payload_len, plain);

                int64_t t0 = esp_timer_get_time();
                memcpy(raw_buf, plain, grp->payload_len);
                raw_buf[0] = RAW_MAGIC_0;
                raw_buf[1] = RAW_MAGIC_1;
                write_u32_le(&raw_buf[2], raw_seq);
                raw_buf[6] = grp->payload_len;
                int64_t t1 = esp_timer_get_time();

                ok = send_frame_and_log(tgrp, "RAW_BASELINE", grp->rate_hz, BENCH_MODE_RAW,
                                        raw_buf, grp->payload_len, t0, t1 - t0,
                                        PROTO_OK, true, true);
            } else {
                bool save_h = (g == PERF_GROUP_COUNT - 1 && i >= PKTS_PER_PERF_GRP - REPLAY_HIST_SIZE);
                ok = send_valid_secure_cmd(tgrp, grp->rate_hz, session_id, &secure_seq,
                                           grp->payload_len, save_h, true);
            }
            if (ok) {
                ok_cnt++;
            }
        }

        double elapsed_s = (double)(grp_t1 - grp_t0) / 1000000.0;
        double actual_hz = (elapsed_s > 0.0) ? ((double)(PKTS_PER_PERF_GRP - 1) / elapsed_s) : 0.0;
        printf("PROGRESS,PERF,%u/%u,%s,%uHz,actual=%.2fHz,L=%uB,ok=%lu/%d\n",
               (unsigned int)(g + 1), (unsigned int)PERF_GROUP_COUNT,
               tgrp, (unsigned int)grp->rate_hz, actual_hz,
               (unsigned int)grp->payload_len, (unsigned long)ok_cnt, PKTS_PER_PERF_GRP);

        vTaskDelay(pdMS_TO_TICKS(GROUP_PAUSE_MS));
    }

    /* ===================================================================== */
    /* PHAN 2A: TAN CONG PHAT LAI (100 REPLAY + 4 VALID XEN KE)              */
    /* ===================================================================== */
    uint8_t plain[PROTO_MAX_PAYLOAD_LEN];
    uint8_t frame[MAX_PACKET_LEN];
    size_t  flen = 0;

    for (int i = 0; i < 100; i++) {
        if ((i % 25) == 0) {
            send_valid_secure_cmd("ATTACK_REPLAY", 25, session_id, &secure_seq,
                                  TEST_SIZES[(i / 25) % TEST_SIZE_COUNT], true, true);
            vTaskDelay(pdMS_TO_TICKS(ATTACK_GAP_MS));
        }

        int subtype = i % 3;
        if (subtype == 0 && s_hist_count > 0) {
            const saved_frame_t *sf = &s_hist[s_hist_count - 1];
            int64_t t0 = esp_timer_get_time();
            send_frame_and_log("ATTACK_REPLAY", "REPLAY_LAST_SEQ", 25, BENCH_MODE_SECURE,
                               sf->buf, sf->len, t0, 0, PROTO_ERR_REPLAY, false, true);
        } else if (subtype == 1 && s_hist_count > 1) {
            size_t idx = (size_t)(i % (int)(s_hist_count - 1));
            const saved_frame_t *sf = &s_hist[idx];
            int64_t t0 = esp_timer_get_time();
            send_frame_and_log("ATTACK_REPLAY", "REPLAY_OLD_SEQ", 25, BENCH_MODE_SECURE,
                               sf->buf, sf->len, t0, 0, PROTO_ERR_REPLAY, false, true);
        } else {
            uint8_t plen = TEST_SIZES[i % TEST_SIZE_COUNT];
            uint32_t old_sess = (session_id > 1) ? (session_id - 1) : 0;
            uint32_t old_seq  = (uint32_t)(100 + i);
            payload_build_demo(old_seq, plen, plain);
            int64_t t0 = esp_timer_get_time();
            proto_encrypt_and_pack(AES_KEY, old_sess, old_seq, plain, plen, frame, sizeof(frame), &flen);
            int64_t t1 = esp_timer_get_time();
            send_frame_and_log("ATTACK_REPLAY", "REPLAY_OLD_SESS", 25, BENCH_MODE_SECURE,
                               frame, flen, t0, t1 - t0, PROTO_ERR_REPLAY, false, true);
        }
        vTaskDelay(pdMS_TO_TICKS(ATTACK_GAP_MS));
    }
    printf("PROGRESS,SECURITY,1/4,ATTACK_REPLAY,100_cases_done\n");
    vTaskDelay(pdMS_TO_TICKS(GROUP_PAUSE_MS));

    /* ===================================================================== */
    /* PHAN 2B: LOI DUONG TRUYEN CRC-16 (100 CRC FAULTS + 4 VALID XEN KE)    */
    /* ===================================================================== */
    for (int i = 0; i < 100; i++) {
        if ((i % 25) == 0) {
            send_valid_secure_cmd("FAULT_CRC", 25, session_id, &secure_seq,
                                  TEST_SIZES[(i / 25) % TEST_SIZE_COUNT], false, true);
            vTaskDelay(pdMS_TO_TICKS(ATTACK_GAP_MS));
        }

        uint8_t plen = TEST_SIZES[i % TEST_SIZE_COUNT];
        secure_seq++;
        payload_build_demo(secure_seq, plen, plain);
        int64_t t0 = esp_timer_get_time();
        proto_encrypt_and_pack(AES_KEY, session_id, secure_seq, plain, plen, frame, sizeof(frame), &flen);
        int64_t t1 = esp_timer_get_time();

        const char *ctype = "CRC_BITFLIP_CIPHER";
        int subtype = i % 4;
        if (subtype == 0) {
            frame[PROTO_HEADER_LEN + (i % plen)] ^= 0x01;
            ctype = "CRC_BITFLIP_CIPHER";
        } else if (subtype == 1) {
            size_t pos = PROTO_HEADER_LEN + (i % (plen - 3));
            frame[pos]     ^= 0xAA;
            frame[pos + 1] ^= 0x55;
            frame[pos + 2] ^= 0xFF;
            ctype = "CRC_BURST_3B";
        } else if (subtype == 2) {
            size_t tag_off = PROTO_HEADER_LEN + plen;
            frame[tag_off + (i % PROTO_TAG_LEN)] ^= 0x10;
            ctype = "CRC_BITFLIP_TAG";
        } else {
            frame[flen - 1] ^= 0x80;
            ctype = "CRC_BAD_CHECKSUM";
        }

        send_frame_and_log("FAULT_CRC", ctype, 25, BENCH_MODE_SECURE,
                           frame, flen, t0, t1 - t0, PROTO_ERR_BAD_CRC, false, true);
        vTaskDelay(pdMS_TO_TICKS(ATTACK_GAP_MS));
    }
    printf("PROGRESS,SECURITY,2/4,FAULT_CRC,100_cases_done\n");
    vTaskDelay(pdMS_TO_TICKS(GROUP_PAUSE_MS));

    /* ===================================================================== */
    /* PHAN 2C: TAN CONG SUA GOI / GIA MAO / SAI KHOA (100 AUTH + 4 VALID)   */
    /* ===================================================================== */
    uint8_t wrong_key[PROTO_AES_KEY_LEN];
    memcpy(wrong_key, AES_KEY, PROTO_AES_KEY_LEN);
    wrong_key[0] ^= 0x01;

    for (int i = 0; i < 100; i++) {
        if ((i % 25) == 0) {
            send_valid_secure_cmd("ATTACK_AUTH", 25, session_id, &secure_seq,
                                  TEST_SIZES[(i / 25) % TEST_SIZE_COUNT], false, true);
            vTaskDelay(pdMS_TO_TICKS(ATTACK_GAP_MS));
        }

        uint8_t plen = TEST_SIZES[i % TEST_SIZE_COUNT];
        secure_seq++;
        payload_build_demo(secure_seq, plen, plain);

        int subtype = i % 4;
        const char *ctype = "TAMPER_CIPHER";
        int64_t t0 = esp_timer_get_time();
        if (subtype == 3) {
            proto_encrypt_and_pack(wrong_key, session_id, secure_seq, plain, plen, frame, sizeof(frame), &flen);
            ctype = "WRONG_AES_KEY";
        } else {
            proto_encrypt_and_pack(AES_KEY, session_id, secure_seq, plain, plen, frame, sizeof(frame), &flen);
            if (subtype == 0) {
                frame[PROTO_HEADER_LEN + (i % plen)] ^= 0x04;
                update_valid_crc(frame, flen);
                ctype = "TAMPER_CIPHER";
            } else if (subtype == 1) {
                write_u32_le(&frame[6], secure_seq + 500U);
                update_valid_crc(frame, flen);
                ctype = "TAMPER_HEADER_AAD";
            } else {
                size_t tag_off = PROTO_HEADER_LEN + plen;
                frame[tag_off + (i % PROTO_TAG_LEN)] ^= 0x20;
                update_valid_crc(frame, flen);
                ctype = "TAMPER_TAG";
            }
        }
        int64_t t1 = esp_timer_get_time();

        send_frame_and_log("ATTACK_AUTH", ctype, 25, BENCH_MODE_SECURE,
                           frame, flen, t0, t1 - t0, PROTO_ERR_AUTH_FAIL, false, true);
        vTaskDelay(pdMS_TO_TICKS(ATTACK_GAP_MS));
    }
    printf("PROGRESS,SECURITY,3/4,ATTACK_AUTH,100_cases_done\n");
    vTaskDelay(pdMS_TO_TICKS(GROUP_PAUSE_MS));

    /* ===================================================================== */
    /* PHAN 2D: KHUNG SAI CAU TRUC (80 INVALID FRAMES + 4 VALID XEN KE)      */
    /* ===================================================================== */
    for (int i = 0; i < 80; i++) {
        if ((i % 20) == 0) {
            send_valid_secure_cmd("FAULT_INVALID", 25, session_id, &secure_seq,
                                  TEST_SIZES[(i / 20) % TEST_SIZE_COUNT], false, true);
            vTaskDelay(pdMS_TO_TICKS(ATTACK_GAP_MS));
        }

        uint8_t plen = TEST_SIZES[i % TEST_SIZE_COUNT];
        secure_seq++;
        payload_build_demo(secure_seq, plen, plain);
        int64_t t0 = esp_timer_get_time();
        proto_encrypt_and_pack(AES_KEY, session_id, secure_seq, plain, plen, frame, sizeof(frame), &flen);
        int64_t t1 = esp_timer_get_time();

        int subtype = i % 4;
        const char *ctype = "INVALID_BAD_SOF";
        proto_err_t exp_e = PROTO_ERR_BAD_SOF;
        size_t send_len   = flen;

        if (subtype == 0) {
            frame[0] = 0xDE;
            frame[1] = 0xAD;
            update_valid_crc(frame, flen);
            ctype = "INVALID_BAD_SOF";
            exp_e = PROTO_ERR_BAD_SOF;
        } else if (subtype == 1) {
            frame[10] = (i % 8 < 4) ? 10 : 200;
            update_valid_crc(frame, flen);
            ctype = "INVALID_LEN_RANGE";
            exp_e = PROTO_ERR_BAD_LENGTH;
        } else if (subtype == 2) {
            send_len = 12;
            ctype = "INVALID_TRUNCATED";
            exp_e = PROTO_ERR_BAD_LENGTH;
        } else {
            memset(&frame[flen], 0xEE, 170 - flen);
            send_len = 170;
            ctype = "INVALID_OVERSIZED";
            exp_e = PROTO_ERR_BAD_LENGTH;
        }

        send_frame_and_log("FAULT_INVALID", ctype, 25, BENCH_MODE_SECURE,
                           frame, send_len, t0, t1 - t0, exp_e, false, true);
        vTaskDelay(pdMS_TO_TICKS(ATTACK_GAP_MS));
    }
    printf("PROGRESS,SECURITY,4/4,FAULT_INVALID,80_cases_done\n");

    printf("=== UNIFIED_TEST_DONE (TOTAL=%lu) ===\n", (unsigned long)s_pkt_idx);
    ESP_LOGI(TAG, "HOAN TAT TOAN BO (%lu goi). Nhan Reset de chay lai.", (unsigned long)s_pkt_idx);
}
