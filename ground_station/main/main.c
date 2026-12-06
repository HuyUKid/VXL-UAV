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

static const char *TAG = "GS_UAV2_TEST";

static const uint8_t UAV_MAC[MAC_ADDR_LEN] = UAV_MAC_ADDR;
static const uint8_t AES_KEY[PROTO_AES_KEY_LEN] = PROTO_AES_PSK_INIT;

/* Goi phan hoi 12 byte tu UAV -> GS de do RTT va nhan ket qua kiem tra */
#define ECHO_MAGIC_0      0xBB
#define ECHO_MAGIC_1      0x66
#define ECHO_LEN          12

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
} echo_rx_t;

static SemaphoreHandle_t g_tx_done_sem = NULL;
static QueueHandle_t     g_echo_queue  = NULL;
static uint32_t          g_pkt_idx     = 0;

/* Luu 1 khung hop le gan nhat de phat lai o Bai test 2 (Replay) */
static uint8_t g_last_valid_frame[PROTO_MAX_FRAME_LEN];
static size_t  g_last_valid_len = 0;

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

static void recalculate_crc16(uint8_t *buf, size_t frame_len)
{
    size_t crc_off = frame_len - PROTO_CRC_LEN;
    uint16_t crc = proto_crc16_ccitt(buf, crc_off);
    buf[crc_off]     = (uint8_t)(crc & 0xFF);
    buf[crc_off + 1] = (uint8_t)((crc >> 8) & 0xFF);
}

static const char *err_code_str(uint8_t code)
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

    if (g_echo_queue == NULL || info == NULL || data == NULL || data_len != ECHO_LEN) {
        return;
    }
    if (memcmp(info->src_addr, UAV_MAC, MAC_ADDR_LEN) != 0) {
        return;
    }
    if (data[0] != ECHO_MAGIC_0 || data[1] != ECHO_MAGIC_1) {
        return;
    }

    echo_rx_t echo = {
        .rx_ts_us    = now_us,
        .seq_id      = read_u32_le(&data[2]),
        .uav_proc_us = read_u32_le(&data[6]),
        .uav_status  = data[10],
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
    uint32_t wire_sess = read_u32_le(&buf[2]);
    uint32_t wire_seq  = read_u32_le(&buf[6]);
    uint8_t  wire_plen = buf[10];
    size_t   tag_off   = PROTO_HEADER_LEN + wire_plen;
    uint16_t wire_crc  = read_u16_le(&buf[len - 2]);

    xQueueReset(g_echo_queue);
    xSemaphoreTake(g_tx_done_sem, 0);

    if (esp_now_send(UAV_MAC, buf, len) == ESP_OK) {
        (void)xSemaphoreTake(g_tx_done_sem, pdMS_TO_TICKS(30));
    }

    echo_rx_t rx = {0};
    bool echo_ok = (xQueueReceive(g_echo_queue, &rx, pdMS_TO_TICKS(ECHO_TIMEOUT_MS)) == pdTRUE);

    if (!log_csv) {
        return;
    }

    g_pkt_idx++;
    const char *exp_str = err_code_str((uint8_t)expected_err);
    const char *uav_str = echo_ok ? err_code_str(rx.uav_status) : "LOST";
    int pass_flag       = (echo_ok && rx.uav_status == (uint8_t)expected_err) ? 1 : 0;
    double rtt_ms       = echo_ok ? ((double)(rx.rx_ts_us - t_start_us) / 1000.0) : 0.0;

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
}

/* ========================================================================= */
/* BAI TEST 1: TRUYEN LENH BINH THUONG (200 goi @ 10 Hz, 4 muc 16..128 B)    */
/* ========================================================================= */
static void run_test_1_valid(uint32_t session_id, uint32_t *io_seq)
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
            payload_build_demo(*io_seq, plen, plain);

            int64_t t0 = esp_timer_get_time();
            proto_encrypt_and_pack(AES_KEY, session_id, *io_seq, plain, plen, frame, sizeof(frame), &flen);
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
static void run_test_2_replay(uint32_t session_id)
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
        proto_encrypt_and_pack(AES_KEY, old_sess, old_seq, plain, plen, frame, sizeof(frame), &flen);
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
static void run_test_3_crc(uint32_t session_id, uint32_t *io_seq)
{
    uint8_t plain[PROTO_MAX_PAYLOAD_LEN];
    uint8_t frame[PROTO_MAX_FRAME_LEN];
    size_t  flen = 0;

    for (int i = 0; i < 100; i++) {
        uint8_t plen = PAYLOAD_SIZES[i % PAYLOAD_SIZE_COUNT];
        (*io_seq)++;
        payload_build_demo(*io_seq, plen, plain);

        int64_t t0 = esp_timer_get_time();
        proto_encrypt_and_pack(AES_KEY, session_id, *io_seq, plain, plen, frame, sizeof(frame), &flen);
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
static void run_test_4_tamper(uint32_t session_id, uint32_t *io_seq)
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
        proto_encrypt_and_pack(AES_KEY, session_id, *io_seq, plain, plen, frame, sizeof(frame), &flen);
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
        proto_encrypt_and_pack(AES_KEY, session_id, *io_seq, plain, plen, frame, sizeof(frame), &flen);
        int64_t t1 = esp_timer_get_time();

        write_u32_le(&frame[6], (*io_seq) + 100U);
        recalculate_crc16(frame, flen);

        send_and_record("AUTH_TAMPER", "TAMPER_AAD", frame, flen, t0, t1 - t0, PROTO_ERR_AUTH_FAIL, true);
        vTaskDelay(pdMS_TO_TICKS(ATTACK_GAP_MS));
    }
    printf("PROGRESS,BAI_4_TAMPER,100_goi_xong\n");
}

void app_main(void)
{
    ESP_LOGI(TAG, "=== GROUND STATION (ESP32-S3) - 4 BAI TEST KPI UAV-2 (500 GOI) ===");
    init_wifi_and_espnow();

    uint32_t session_id = load_and_increment_session_id();
    uint32_t seq_id = 0;

    vTaskDelay(pdMS_TO_TICKS(2500));

    /* 2 goi warm-up dong bo SessionID trong NVS cua UAV truoc khi bat dau do */
    uint8_t plain[PROTO_MAX_PAYLOAD_LEN];
    uint8_t frame[PROTO_MAX_FRAME_LEN];
    size_t  flen = 0;
    for (int w = 0; w < 2; w++) {
        seq_id++;
        payload_build_demo(seq_id, 16, plain);
        int64_t t0 = esp_timer_get_time();
        proto_encrypt_and_pack(AES_KEY, session_id, seq_id, plain, 16, frame, sizeof(frame), &flen);
        send_and_record("WARMUP", "WARMUP", frame, flen, t0, 0, PROTO_OK, false);
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    vTaskDelay(pdMS_TO_TICKS(200));

    printf("CSV_HEADER,pkt_idx,test_name,case_type,sof_hex,session_id,seq_id,payload_len,cipher_hex,tag_hex,crc16_hex,frame_len,overhead_b,enc_us,dec_us,rtt_ms,expected,uav_result,pass,echo_ok\n");

    run_test_1_valid(session_id, &seq_id);
    run_test_2_replay(session_id);
    run_test_3_crc(session_id, &seq_id);
    run_test_4_tamper(session_id, &seq_id);

    printf("=== UAV2_TEST_DONE (TOTAL=%lu) ===\n", (unsigned long)g_pkt_idx);
    ESP_LOGI(TAG, "HOAN TAT 4 BAI TEST (%lu goi).", (unsigned long)g_pkt_idx);
}
