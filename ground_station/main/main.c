#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "esp_event.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_now.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "gs_led.h"
#include "link_config.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "payload_source.h"
#include "proto_bench_modes.h"
#include "proto_crypto.h"
#include "proto_frame.h"

static const char *TAG = "GS_UAV2_TEST";
static proto_bench_ctx_t g_bench_ctx;

static const uint8_t UAV_MAC[MAC_ADDR_LEN] = UAV_MAC_ADDR;
static const uint8_t AES_KEY[PROTO_AES_KEY_LEN] = PROTO_AES_PSK_INIT;

#define CMD_RATE_HZ       10     /* 10 Hz >= 5 Hz (gap doi muc toi thieu de bai) */
#define CMD_PERIOD_MS     100    /* 1000 ms / 10 Hz = 100 ms */
#define ATTACK_GAP_MS     40
#define ECHO_TIMEOUT_MS   50

static const uint8_t PAYLOAD_SIZES[] = { 16, 32, 64, 128 };
#define PAYLOAD_SIZE_COUNT (sizeof(PAYLOAD_SIZES) / sizeof(PAYLOAD_SIZES[0]))

typedef struct {
    int64_t  rx_ts_us;
    uint32_t seq_id;
    uint32_t uav_proc_us;
    uint8_t  uav_status;
    int8_t   rssi_dbm;
} echo_rx_t;

static SemaphoreHandle_t g_tx_done_sem = NULL;
static QueueHandle_t     g_echo_queue  = NULL;
static uint32_t          g_pkt_idx     = 0;
static int64_t           g_last_payload_us = 0;
static int64_t           g_nvs_init_us = 0;
static int64_t           g_wifi_espnow_init_us = 0;

/* Luu 1 khung hop le gan nhat de phat lai o Bai test 2 (Replay) */
static uint8_t g_last_valid_frame[PROTO_MAX_FRAME_LEN];
static size_t  g_last_valid_len = 0;

static void recalculate_crc16(uint8_t *buf, size_t frame_len)
{
    size_t crc_off = frame_len - PROTO_CRC_LEN;
    uint16_t crc = proto_crc16_ccitt(buf, crc_off);
    proto_write_u16_le(&buf[crc_off], crc);
}

/* [CALLBACK 1] Bao gui xong goi ESP-NOW */
static void on_data_sent(const uint8_t *mac_addr, esp_now_send_status_t status)
{
    (void)mac_addr;
    (void)status;
    if (g_tx_done_sem != NULL) {
        xSemaphoreGive(g_tx_done_sem);
    }
}

/* [CALLBACK 2] Nhan goi phan hoi 12 byte tu UAV -> chot moc thoi gian do RTT */
static void on_data_recv(const esp_now_recv_info_t *info, const uint8_t *data, int data_len)
{
    int64_t now_us = esp_timer_get_time();

    if (g_echo_queue == NULL || info == NULL || data == NULL || data_len != LINK_ECHO_LEN) {
        return;
    }
    if (memcmp(info->src_addr, UAV_MAC, MAC_ADDR_LEN) != 0) {
        return;
    }
    if (data[0] != LINK_ECHO_MAGIC_0 || data[1] != LINK_ECHO_MAGIC_1) {
        return;
    }

    echo_rx_t echo = {
        .rx_ts_us    = now_us,
        .seq_id      = proto_read_u32_le(&data[2]),
        .uav_proc_us = proto_read_u32_le(&data[6]),
        .uav_status  = data[10],
        .rssi_dbm    = (info->rx_ctrl != NULL) ? (int8_t)info->rx_ctrl->rssi : 0,
    };
    xQueueSend(g_echo_queue, &echo, 0);
}

/* Doc va tang SessionID trong NVS moi lan khoi dong */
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

static void init_wifi_and_espnow(void)
{
    int64_t t_nvs0 = esp_timer_get_time();
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);
    int64_t t_nvs1 = esp_timer_get_time();
    g_nvs_init_us = t_nvs1 - t_nvs0;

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
    g_wifi_espnow_init_us = esp_timer_get_time() - t_nvs1;
}

/* Gui 1 khung qua ESP-NOW, cho phan hoi 12 byte tu UAV va in 1 dong CSV_ROW */
static void send_and_record(const char *test_name,
                            const char *case_type,
                            const uint8_t *buf,
                            size_t len,
                            int64_t t_start_us,
                            int64_t enc_us,
                            proto_err_t expected_err,
                            bool log_csv)
{
    uint32_t wire_sess = proto_read_u32_le(&buf[2]);
    uint32_t wire_seq  = proto_read_u32_le(&buf[6]);
    uint8_t  wire_plen = buf[10];
    size_t   tag_off   = PROTO_HEADER_LEN + wire_plen;
    uint16_t wire_crc  = proto_read_u16_le(&buf[len - 2]);

    xQueueReset(g_echo_queue);
    xSemaphoreTake(g_tx_done_sem, 0);

    int64_t t_tx0 = esp_timer_get_time();
    esp_err_t send_ret = esp_now_send(UAV_MAC, buf, len);
    int64_t t_tx_api = esp_timer_get_time();
    if (send_ret == ESP_OK) {
        (void)xSemaphoreTake(g_tx_done_sem, pdMS_TO_TICKS(30));
    }
    int64_t t_tx_done = esp_timer_get_time();

    echo_rx_t rx = {0};
    bool echo_ok = (xQueueReceive(g_echo_queue, &rx, pdMS_TO_TICKS(ECHO_TIMEOUT_MS)) == pdTRUE);
    int64_t t_echo_done = esp_timer_get_time();

    if (!log_csv) {
        g_last_payload_us = 0;
        return;
    }

    int64_t tx_call_us   = t_tx_api - t_tx0;
    int64_t tx_cb_us     = t_tx_done - t_tx0;
    int64_t echo_wait_us = echo_ok ? (rx.rx_ts_us - t_tx_done) : (t_echo_done - t_tx_done);
    int64_t payload_us   = g_last_payload_us;
    g_last_payload_us    = 0;

    g_pkt_idx++;
    const char *exp_str = proto_err_to_str(expected_err);
    const char *uav_str = echo_ok ? proto_err_to_str((proto_err_t)rx.uav_status) : "LOST";
    int pass_flag       = (echo_ok && rx.uav_status == (uint8_t)expected_err) ? 1 : 0;
    double rtt_ms       = echo_ok ? ((double)(rx.rx_ts_us - t_start_us) / 1000.0) : 0.0;

    int64_t t_ser0 = esp_timer_get_time();
    printf("CSV_ROW,%lu,%s,%s,%02X%02X,%lu,%lu,%u,%02X%02X%02X%02X,%02X%02X%02X%02X,%04X,%u,%u,%lld,%lu,%.3f,%s,%s,%d,%d\n",
           (unsigned long)g_pkt_idx,
           test_name,
           case_type,
           buf[0], buf[1],
           (unsigned long)wire_sess,
           (unsigned long)wire_seq,
           (unsigned int)wire_plen,
           buf[11], buf[12], buf[13], buf[14],
           buf[tag_off], buf[tag_off + 1], buf[tag_off + 2], buf[tag_off + 3],
           (unsigned int)wire_crc,
           (unsigned int)len,
           (unsigned int)PROTO_OVERHEAD_LEN,
           (long long)enc_us,
           (unsigned long)(echo_ok ? rx.uav_proc_us : 0),
           rtt_ms,
           exp_str,
           uav_str,
           pass_flag,
           echo_ok ? 1 : 0);
    int64_t serial_us = esp_timer_get_time() - t_ser0;

    int64_t t_led0 = esp_timer_get_time();
    if (expected_err == PROTO_OK) {
        if (echo_ok && rx.uav_status == (uint8_t)PROTO_OK) {
            if ((wire_seq % 2U) == 0U) {
                gs_led_set_rgb(0, 32, 0);
            } else {
                gs_led_set_rgb(0, 0, 0);
            }
        } else {
            gs_led_set_rgb(40, 0, 0);
        }
    } else {
        if (echo_ok && pass_flag == 1) {
            gs_led_set_rgb(0, 0, 32);
        } else {
            gs_led_set_rgb(40, 0, 0);
        }
    }
    int64_t led_rmt_us = esp_timer_get_time() - t_led0;

    printf("PERIPH_ROW,%lu,%s,%u,%lld,%lld,%lld,%lld,%lld,%lu,%lld,%lld,%d,%d\n",
           (unsigned long)g_pkt_idx,
           test_name,
           (unsigned int)wire_plen,
           (long long)payload_us,
           (long long)enc_us,
           (long long)tx_call_us,
           (long long)tx_cb_us,
           (long long)echo_wait_us,
           (unsigned long)(echo_ok ? rx.uav_proc_us : 0),
           (long long)led_rmt_us,
           (long long)serial_us,
           (int)(echo_ok ? rx.rssi_dbm : 0),
           echo_ok ? 1 : 0);
}

/* ========================================================================= */
/* BAI TEST 1: TRUYEN LENH BINH THUONG (200 goi @ 10 Hz, 4 muc 16..128 B)    */
/* ========================================================================= */
static void run_test_1_valid(proto_crypto_ctx_t *crypto_ctx, uint32_t session_id, uint32_t *io_seq)
{
    uint8_t plain[PROTO_MAX_PAYLOAD_LEN];
    uint8_t frame[PROTO_MAX_FRAME_LEN];
    size_t  flen = 0;

    for (size_t s = 0; s < PAYLOAD_SIZE_COUNT; s++) {
        uint8_t plen = PAYLOAD_SIZES[s];
        TickType_t last_wake = xTaskGetTickCount();

        for (int i = 0; i < 50; i++) {
            if (i > 0) {
                vTaskDelayUntil(&last_wake, pdMS_TO_TICKS(CMD_PERIOD_MS));
            }
            (*io_seq)++;
            int64_t tp0 = esp_timer_get_time();
            payload_build_demo(*io_seq, plen, plain);
            g_last_payload_us = esp_timer_get_time() - tp0;

            int64_t t0 = esp_timer_get_time();
            proto_encrypt_and_pack(crypto_ctx, session_id, *io_seq, plain, plen, frame, sizeof(frame), &flen);
            int64_t t1 = esp_timer_get_time();

            /* Luu lai goi hop le cuoi cung de dung cho Bai test 2 (Replay) */
            memcpy(g_last_valid_frame, frame, flen);
            g_last_valid_len = flen;

            send_and_record("VALID_CMD", "VALID_CMD", frame, flen, t0, t1 - t0, PROTO_OK, true);
        }
        printf("PROGRESS,BAI_1_VALID,L=%uB,50_goi_xong\n", (unsigned int)plen);
        vTaskDelay(pdMS_TO_TICKS(300));
    }
}

/* ========================================================================= */
/* BAI TEST 2: CHONG PHAT LAI - REPLAY (100 goi: 50 cung phien + 50 phien cu)*/
/* ========================================================================= */
static void run_test_2_replay(proto_crypto_ctx_t *crypto_ctx, uint32_t session_id)
{
    uint8_t plain[PROTO_MAX_PAYLOAD_LEN];
    uint8_t frame[PROTO_MAX_FRAME_LEN];
    size_t  flen = 0;

    /* 50 goi phat lai dung khung hop le vua gui truoc do (kiem chung SeqID) */
    for (int i = 0; i < 50; i++) {
        int64_t t0 = esp_timer_get_time();
        send_and_record("REPLAY", "REPLAY_SAME_SESS",
                        g_last_valid_frame, g_last_valid_len, t0, 0, PROTO_ERR_REPLAY, true);
        vTaskDelay(pdMS_TO_TICKS(ATTACK_GAP_MS));
    }

    /* 50 goi tao tu ma phien cu SessionID - 1 (kiem chung SessionID luu NVS) */
    uint32_t old_sess = (session_id > 1) ? (session_id - 1) : 0;
    for (int i = 0; i < 50; i++) {
        uint8_t plen = PAYLOAD_SIZES[i % PAYLOAD_SIZE_COUNT];
        uint32_t old_seq = (uint32_t)(i + 1);
        payload_build_demo(old_seq, plen, plain);

        int64_t t0 = esp_timer_get_time();
        proto_encrypt_and_pack(crypto_ctx, old_sess, old_seq, plain, plen, frame, sizeof(frame), &flen);
        int64_t t1 = esp_timer_get_time();

        send_and_record("REPLAY", "REPLAY_OLD_SESS", frame, flen, t0, t1 - t0, PROTO_ERR_REPLAY, true);
        vTaskDelay(pdMS_TO_TICKS(ATTACK_GAP_MS));
    }
    printf("PROGRESS,BAI_2_REPLAY,100_goi_xong\n");
    vTaskDelay(pdMS_TO_TICKS(300));
}

/* ========================================================================= */
/* BAI TEST 3: LOI DUONG TRUYEN - CRC-16 (100 goi tu dao 1 bit du lieu)      */
/* ========================================================================= */
static void run_test_3_crc(proto_crypto_ctx_t *crypto_ctx, uint32_t session_id, uint32_t *io_seq)
{
    uint8_t plain[PROTO_MAX_PAYLOAD_LEN];
    uint8_t frame[PROTO_MAX_FRAME_LEN];
    size_t  flen = 0;

    for (int i = 0; i < 100; i++) {
        uint8_t plen = PAYLOAD_SIZES[i % PAYLOAD_SIZE_COUNT];
        (*io_seq)++;
        payload_build_demo(*io_seq, plen, plain);

        int64_t t0 = esp_timer_get_time();
        proto_encrypt_and_pack(crypto_ctx, session_id, *io_seq, plain, plen, frame, sizeof(frame), &flen);
        int64_t t1 = esp_timer_get_time();

        /* Tu dao 1 bit trong phan Ciphertext de mo phong nhieu tren song */
        frame[PROTO_HEADER_LEN + (i % plen)] ^= 0x01;

        send_and_record("CRC_ERROR", "CRC_BITFLIP", frame, flen, t0, t1 - t0, PROTO_ERR_BAD_CRC, true);
        vTaskDelay(pdMS_TO_TICKS(ATTACK_GAP_MS));
    }
    printf("PROGRESS,BAI_3_CRC,100_goi_xong\n");
    vTaskDelay(pdMS_TO_TICKS(300));
}

/* ========================================================================= */
/* BAI TEST 4: TAN CONG SUA GOI - AES-GCM & AAD (50 sua Cipher + 50 sua AAD) */
/* ========================================================================= */
static void run_test_4_tamper(proto_crypto_ctx_t *crypto_ctx, uint32_t session_id, uint32_t *io_seq)
{
    uint8_t plain[PROTO_MAX_PAYLOAD_LEN];
    uint8_t frame[PROTO_MAX_FRAME_LEN];
    size_t  flen = 0;

    /* 50 goi sua 1 bit Ciphertext roi tu tinh lai CRC-16 moi cho hop le */
    for (int i = 0; i < 50; i++) {
        uint8_t plen = PAYLOAD_SIZES[i % PAYLOAD_SIZE_COUNT];
        (*io_seq)++;
        payload_build_demo(*io_seq, plen, plain);

        int64_t t0 = esp_timer_get_time();
        proto_encrypt_and_pack(crypto_ctx, session_id, *io_seq, plain, plen, frame, sizeof(frame), &flen);
        int64_t t1 = esp_timer_get_time();

        frame[PROTO_HEADER_LEN + (i % plen)] ^= 0x04;
        recalculate_crc16(frame, flen);

        send_and_record("AUTH_TAMPER", "TAMPER_CIPHER", frame, flen, t0, t1 - t0, PROTO_ERR_AUTH_FAIL, true);
        vTaskDelay(pdMS_TO_TICKS(ATTACK_GAP_MS));
    }

    /* 50 goi sua SeqID trong Header (+100) roi tinh lai CRC -> kiem chung bao ve AAD */
    for (int i = 0; i < 50; i++) {
        uint8_t plen = PAYLOAD_SIZES[i % PAYLOAD_SIZE_COUNT];
        (*io_seq)++;
        payload_build_demo(*io_seq, plen, plain);

        int64_t t0 = esp_timer_get_time();
        proto_encrypt_and_pack(crypto_ctx, session_id, *io_seq, plain, plen, frame, sizeof(frame), &flen);
        int64_t t1 = esp_timer_get_time();

        proto_write_u32_le(&frame[6], (*io_seq) + 100U);
        recalculate_crc16(frame, flen);

        send_and_record("AUTH_TAMPER", "TAMPER_AAD", frame, flen, t0, t1 - t0, PROTO_ERR_AUTH_FAIL, true);
        vTaskDelay(pdMS_TO_TICKS(ATTACK_GAP_MS));
    }
    printf("PROGRESS,BAI_4_TAMPER,100_goi_xong\n");
}

typedef struct {
    uint32_t free_heap;
    uint32_t min_free_heap;
    uint32_t largest_block;
    uint32_t stack_hwm_b;
} ram_snapshot_t;

static ram_snapshot_t capture_ram_snapshot(void)
{
    ram_snapshot_t s = {
        .free_heap     = esp_get_free_heap_size(),
        .min_free_heap = esp_get_minimum_free_heap_size(),
        .largest_block = (uint32_t)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT),
        .stack_hwm_b   = (uint32_t)uxTaskGetStackHighWaterMark(NULL),
    };
    return s;
}

static void print_ram_snapshot(const char *stage, const ram_snapshot_t *s)
{
    printf("RAM_STAT,GS,%s,%lu,%lu,%lu,%lu\n",
           stage,
           (unsigned long)s->free_heap,
           (unsigned long)s->min_free_heap,
           (unsigned long)s->largest_block,
           (unsigned long)s->stack_hwm_b);
}

/* ========================================================================= */
/* BAI TEST 5: TANG KICH THUOC GOI DEN GIOI HAN (16..221 B va vuot 250 B)    */
/* ========================================================================= */
static void run_test_5_limit(proto_crypto_ctx_t *crypto_ctx, uint32_t session_id, uint32_t *io_seq)
{
    static const uint16_t LIMIT_SIZES[] = { 16, 32, 64, 128, 160, 192, 221, 222, 240 };
    uint8_t plain[256];
    uint8_t frame[300];

    for (size_t s = 0; s < (sizeof(LIMIT_SIZES) / sizeof(LIMIT_SIZES[0])); s++) {
        uint16_t plen = LIMIT_SIZES[s];
        int repeats = (plen <= PROTO_MAX_PAYLOAD_LEN) ? 10 : 5;

        for (int i = 0; i < repeats; i++) {
            (*io_seq)++;
            size_t flen = 0;
            proto_err_t perr = PROTO_ERR_BAD_LENGTH;
            esp_err_t esp_ret = ESP_OK;
            int64_t enc_us = 0;
            echo_rx_t rx = {0};
            bool echo_ok = false;
            double rtt_ms = 0.0;

            if (plen <= PROTO_MAX_PAYLOAD_LEN) {
                payload_build_demo(*io_seq, (uint8_t)plen, plain);
                int64_t t0 = esp_timer_get_time();
                perr = proto_encrypt_and_pack(crypto_ctx, session_id, *io_seq, plain, (uint8_t)plen, frame, sizeof(frame), &flen);
                int64_t t1 = esp_timer_get_time();
                enc_us = t1 - t0;

                if (perr == PROTO_OK) {
                    xQueueReset(g_echo_queue);
                    xSemaphoreTake(g_tx_done_sem, 0);
                    esp_ret = esp_now_send(UAV_MAC, frame, flen);
                    if (esp_ret == ESP_OK) {
                        (void)xSemaphoreTake(g_tx_done_sem, pdMS_TO_TICKS(30));
                        echo_ok = (xQueueReceive(g_echo_queue, &rx, pdMS_TO_TICKS(ECHO_TIMEOUT_MS)) == pdTRUE);
                        if (echo_ok) {
                            rtt_ms = (double)(rx.rx_ts_us - t0) / 1000.0;
                        }
                    }
                }
            } else {
                /* Vuot tran 221 B (khung > 250 B): thu ca proto_encrypt_and_pack lan esp_now_send */
                memset(plain, 0xA5, sizeof(plain));
                memset(frame, 0xA5, sizeof(frame));
                perr = proto_encrypt_and_pack(crypto_ctx, session_id, *io_seq, plain, (uint8_t)plen, frame, sizeof(frame), &flen);
                flen = PROTO_OVERHEAD_LEN + plen;
                esp_ret = esp_now_send(UAV_MAC, frame, flen);
            }

            const char *uav_str = (plen > PROTO_MAX_PAYLOAD_LEN)
                                  ? "LIMIT_REJECT"
                                  : (echo_ok ? proto_err_to_str((proto_err_t)rx.uav_status) : "LOST");
            printf("LIMIT_ROW,%u,%u,%s,%s,%d,%s,%lld,%lu,%.3f\n",
                   (unsigned int)plen,
                   (unsigned int)flen,
                   proto_err_to_str(perr),
                   esp_err_to_name(esp_ret),
                   echo_ok ? 1 : 0,
                   uav_str,
                   (long long)enc_us,
                   (unsigned long)(echo_ok ? rx.uav_proc_us : 0),
                   rtt_ms);
            vTaskDelay(pdMS_TO_TICKS(60));
        }
    }
    printf("PROGRESS,BAI_5_LIMIT,xong\n");
}

static void run_micro_bench(proto_bench_ctx_t *bench_ctx)
{
    static const uint8_t MICRO_SIZES[] = { 16, 64, 128, 221 };
    uint8_t plain[PROTO_MAX_PAYLOAD_LEN];
    uint8_t frame[PROTO_MAX_FRAME_LEN];
    proto_frame_t dec_frame;
    size_t flen = 0;

    for (size_t i = 0; i < sizeof(plain); i++) {
        plain[i] = (uint8_t)(i ^ 0x5A);
    }

    for (int m = 0; m < 4; m++) {
        proto_bench_mode_t mode = (proto_bench_mode_t)m;
        bool use_asm_crc = (mode == PROTO_MODE_SW_ASM || mode == PROTO_MODE_HW_ASM);

        for (size_t s = 0; s < sizeof(MICRO_SIZES); s++) {
            uint8_t plen = MICRO_SIZES[s];
            int64_t t_enc0 = esp_timer_get_time();
            for (int it = 0; it < 50; it++) {
                proto_bench_encrypt_and_pack(bench_ctx, mode, 888U, (uint32_t)(it + 1),
                                             plain, plen, frame, sizeof(frame), &flen);
            }
            double enc_avg = (double)(esp_timer_get_time() - t_enc0) / 50.0;

            int64_t t_dec0 = esp_timer_get_time();
            for (int it = 0; it < 50; it++) {
                proto_replay_state_t rs = { .last_session_id = 888U, .last_seq_id = 0 };
                proto_bench_unpack_and_decrypt(bench_ctx, mode, frame, flen, &rs, &dec_frame, NULL);
            }
            double dec_avg = (double)(esp_timer_get_time() - t_dec0) / 50.0;

            volatile uint16_t crc_sink = 0;
            size_t crc_len = flen - PROTO_CRC_LEN;
            int64_t t_crc0 = esp_timer_get_time();
            for (int it = 0; it < 500; it++) {
                crc_sink ^= use_asm_crc
                            ? proto_crc16_ccitt_asm(frame, crc_len)
                            : proto_crc16_ccitt(frame, crc_len);
            }
            double crc_avg = (double)(esp_timer_get_time() - t_crc0) / 500.0;
            (void)crc_sink;

            printf("MICRO_BENCH,GS,%s,%u,%.2f,%.2f,%.2f\n",
                   proto_bench_mode_name(mode), (unsigned int)plen, enc_avg, dec_avg, crc_avg);
        }
    }
}

/* ========================================================================= */
/* BAI TEST 6: TONG HOP 4 CHE DO (SW_C, SW_ASM, HW_C, HW_ASM) x 5 KICH THUOC */
/* ========================================================================= */
static void run_test_6_modes(proto_bench_ctx_t *bench_ctx, uint32_t session_id)
{
    static const uint8_t MODE_SIZES[] = { 16, 32, 64, 128, 221 };
    uint8_t plain[PROTO_MAX_PAYLOAD_LEN];
    uint8_t frame[PROTO_MAX_FRAME_LEN];
    size_t  flen = 0;

    for (int m = 0; m < 4; m++) {
        proto_bench_mode_t mode = (proto_bench_mode_t)m;
        uint32_t mode_seq = (uint32_t)(m + 1) * 10000U;

        for (size_t s = 0; s < sizeof(MODE_SIZES); s++) {
            uint8_t plen = MODE_SIZES[s];
            for (int i = 0; i < 15; i++) {
                mode_seq++;
                payload_build_demo(mode_seq, plen, plain);

                int64_t t0 = esp_timer_get_time();
                proto_err_t perr = proto_bench_encrypt_and_pack(
                    bench_ctx, mode, session_id, mode_seq, plain, plen, frame, sizeof(frame), &flen);
                int64_t enc_us = esp_timer_get_time() - t0;

                echo_rx_t rx = {0};
                bool echo_ok = false;
                double rtt_ms = 0.0;

                if (perr == PROTO_OK) {
                    xQueueReset(g_echo_queue);
                    xSemaphoreTake(g_tx_done_sem, 0);
                    if (esp_now_send(UAV_MAC, frame, flen) == ESP_OK) {
                        (void)xSemaphoreTake(g_tx_done_sem, pdMS_TO_TICKS(30));
                        echo_ok = (xQueueReceive(g_echo_queue, &rx, pdMS_TO_TICKS(ECHO_TIMEOUT_MS)) == pdTRUE);
                        if (echo_ok) {
                            rtt_ms = (double)(rx.rx_ts_us - t0) / 1000.0;
                        }
                    }
                }

                if (echo_ok && rx.uav_status == (uint8_t)PROTO_OK) {
                    gs_led_set_rgb(0, (mode_seq % 2U) == 0U ? 32 : 0, 0);
                } else {
                    gs_led_set_rgb(40, 0, 0);
                }

                const char *uav_str = echo_ok ? proto_err_to_str((proto_err_t)rx.uav_status) : "LOST";
                printf("MODE_ROW,%s,%u,%u,%lld,%lu,%.3f,%d,%d,%s\n",
                       proto_bench_mode_name(mode),
                       (unsigned int)plen,
                       (unsigned int)flen,
                       (long long)enc_us,
                       (unsigned long)(echo_ok ? rx.uav_proc_us : 0),
                       rtt_ms,
                       (int)(echo_ok ? rx.rssi_dbm : 0),
                       echo_ok ? 1 : 0,
                       uav_str);
                vTaskDelay(pdMS_TO_TICKS(55));
            }
        }
        printf("PROGRESS,BAI_6_%s,75_goi_xong\n", proto_bench_mode_name(mode));
    }

    run_micro_bench(bench_ctx);
    printf("PROGRESS,BAI_6_MODES,300_goi_xong\n");
}

void app_main(void)
{
    ram_snapshot_t ram_boot = capture_ram_snapshot();
    ESP_LOGI(TAG, "=== GROUND STATION (ESP32-S3) - 4 BAI TEST KPI UAV-2 (500 GOI) ===");
    init_wifi_and_espnow();
    int64_t t_led_i0 = esp_timer_get_time();
    gs_led_init();
    int64_t led_rmt_init_us = esp_timer_get_time() - t_led_i0;

    int64_t t_cr0 = esp_timer_get_time();
    ESP_ERROR_CHECK(proto_bench_init(&g_bench_ctx, AES_KEY) == PROTO_OK ? ESP_OK : ESP_FAIL);
    int64_t crypto_init_us = esp_timer_get_time() - t_cr0;
    bool self_ok = proto_bench_self_test(&g_bench_ctx);
    ram_snapshot_t ram_after_wifi = capture_ram_snapshot();

    int64_t t_nvs_rw0 = esp_timer_get_time();
    uint32_t session_id = load_and_increment_session_id();
    int64_t nvs_rw_us = esp_timer_get_time() - t_nvs_rw0;
    uint32_t seq_id = 0;

    vTaskDelay(pdMS_TO_TICKS(2500));

    printf("BENCH_SELFTEST,GS,%s\n", self_ok ? "PASS" : "FAIL");
    ESP_ERROR_CHECK(self_ok ? ESP_OK : ESP_FAIL);

    /* 2 goi warm-up dong bo SessionID trong NVS cua UAV truoc khi bat dau do */
    uint8_t plain[PROTO_MAX_PAYLOAD_LEN];
    uint8_t frame[PROTO_MAX_FRAME_LEN];
    size_t  flen = 0;
    for (int w = 0; w < 2; w++) {
        seq_id++;
        payload_build_demo(seq_id, 16, plain);
        int64_t t0 = esp_timer_get_time();
        proto_encrypt_and_pack(&g_bench_ctx.hw_ctx, session_id, seq_id, plain, 16, frame, sizeof(frame), &flen);
        send_and_record("WARMUP", "WARMUP", frame, flen, t0, 0, PROTO_OK, false);
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    vTaskDelay(pdMS_TO_TICKS(200));

    print_ram_snapshot("BOOT", &ram_boot);
    print_ram_snapshot("AFTER_WIFI_CRYPTO", &ram_after_wifi);
    printf("PERIPH_INIT,GS,%lld,%lld,%lld,%lld,%lld\n",
           (long long)g_nvs_init_us,
           (long long)g_wifi_espnow_init_us,
           (long long)led_rmt_init_us,
           (long long)crypto_init_us,
           (long long)nvs_rw_us);
    printf("CSV_HEADER,pkt_idx,test_name,case_type,sof_hex,session_id,seq_id,payload_len,cipher_hex,tag_hex,crc16_hex,frame_len,overhead_b,enc_us,dec_us,rtt_ms,expected,uav_result,pass,echo_ok\n");

    run_test_1_valid(&g_bench_ctx.hw_ctx, session_id, &seq_id);
    ram_snapshot_t ram_after_valid = capture_ram_snapshot();
    print_ram_snapshot("AFTER_VALID", &ram_after_valid);

    run_test_2_replay(&g_bench_ctx.hw_ctx, session_id);
    run_test_3_crc(&g_bench_ctx.hw_ctx, session_id, &seq_id);
    run_test_4_tamper(&g_bench_ctx.hw_ctx, session_id, &seq_id);
    run_test_5_limit(&g_bench_ctx.hw_ctx, session_id, &seq_id);
    run_test_6_modes(&g_bench_ctx, session_id);

    ram_snapshot_t ram_after_all = capture_ram_snapshot();
    print_ram_snapshot("AFTER_ALL", &ram_after_all);

    proto_bench_deinit(&g_bench_ctx);
    gs_led_set_rgb(0, 0, 0);
    printf("=== UAV2_TEST_DONE (TOTAL=%lu) ===\n", (unsigned long)g_pkt_idx);
    ESP_LOGI(TAG, "HOAN TAT 4 BAI TEST (%lu goi).", (unsigned long)g_pkt_idx);
}
