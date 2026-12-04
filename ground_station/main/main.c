#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_now.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "link_config.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "payload_source.h"
#include "proto_crypto.h"
#include "proto_frame.h"

static const char *TAG = "GS_CSV_TEST";

static const uint8_t UAV_MAC[MAC_ADDR_LEN] = UAV_MAC_ADDR;
static const uint8_t AES_KEY[PROTO_AES_KEY_LEN] = PROTO_AES_PSK_INIT;
static SemaphoreHandle_t g_tx_done_sem = NULL;
static volatile bool g_tx_send_ok = false;

static const uint8_t TEST_SIZES[] = { 16, 32, 64, 128 };
#define TEST_SIZE_COUNT   (sizeof(TEST_SIZES) / sizeof(TEST_SIZES[0]))

/* Khoang cach 45 ms/goi de kip in tron ven tung dong CSV chi tiet (115200 baud) ma khong rot goi */
#define TX_GAP_MS         45
#define SUITE_PAUSE_MS    1800

/* Bo nho truot luu 5 goi hop le gan nhat de test Replay da dang (seq-1, seq-3, seq-5...) */
#define REPLAY_HIST_SIZE  5
typedef struct {
    uint8_t buf[PROTO_MAX_FRAME_LEN];
    size_t  len;
} saved_frame_t;

static saved_frame_t s_hist[REPLAY_HIST_SIZE];
static size_t s_hist_count = 0;
static uint32_t s_pkt_idx = 0;

/* --- Cac ham nho doc/ghi Little-Endian --- */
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

/* [HAM 1] Callback ESP-NOW mo khoa Binary Semaphore ngay khi gui xong */
static void on_data_sent(const uint8_t *mac_addr, esp_now_send_status_t status)
{
    (void)mac_addr;
    g_tx_send_ok = (status == ESP_NOW_SEND_SUCCESS);
    if (g_tx_done_sem != NULL) {
        xSemaphoreGive(g_tx_done_sem);
    }
}

/* [HAM 2] Doc va tang SessionID trong NVS moi lan khoi dong */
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

/* [HAM 3] Khoi tao NVS, Wi-Fi STA (Channel 1) va ESP-NOW */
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
    configASSERT(g_tx_done_sem != NULL);

    ESP_ERROR_CHECK(esp_now_init());
    ESP_ERROR_CHECK(esp_now_register_send_cb(on_data_sent));

    esp_now_peer_info_t peer = {0};
    memcpy(peer.peer_addr, UAV_MAC, MAC_ADDR_LEN);
    peer.channel = WIFI_CHANNEL;
    peer.ifidx = WIFI_IF_STA;
    peer.encrypt = false;
    ESP_ERROR_CHECK(esp_now_add_peer(&peer));
}

/*
 * [HAM 4] Gui 1 khung qua ESP-NOW va in 1 dong CSV_TX ghi day du tung thanh phan khung:
 *   pkt_idx,suite,case_type,expected_uav,sof_hex,session_id,seq_id,payload_len,
 *   frame_len,cipher4_hex,tag4_hex,crc16_hex,enc_us,tx_cb_ok
 */
static bool send_and_log_csv(const char *suite_name,
                             const char *case_type,
                             const char *expected_uav,
                             const uint8_t *buf,
                             size_t len,
                             int64_t enc_us)
{
    s_pkt_idx++;

    xSemaphoreTake(g_tx_done_sem, 0);
    g_tx_send_ok = false;

    bool sent = false;
    if (esp_now_send(UAV_MAC, buf, len) == ESP_OK) {
        if (xSemaphoreTake(g_tx_done_sem, pdMS_TO_TICKS(100)) == pdTRUE) {
            sent = g_tx_send_ok;
        }
    }

    /* Trich xuat cac truong thuc te dang bay tren song de ghi vao CSV */
    uint8_t sof0 = (len >= 1) ? buf[0] : 0;
    uint8_t sof1 = (len >= 2) ? buf[1] : 0;
    uint32_t f_sess = (len >= 6) ? read_u32_le(&buf[2]) : 0;
    uint32_t f_seq  = (len >= 10) ? read_u32_le(&buf[6]) : 0;
    uint8_t f_plen  = (len >= 11) ? buf[10] : 0;

    uint8_t c0 = 0, c1 = 0, c2 = 0, c3 = 0;
    if (len >= PROTO_HEADER_LEN + 4) {
        c0 = buf[PROTO_HEADER_LEN + 0];
        c1 = buf[PROTO_HEADER_LEN + 1];
        c2 = buf[PROTO_HEADER_LEN + 2];
        c3 = buf[PROTO_HEADER_LEN + 3];
    }

    uint8_t t0 = 0, t1 = 0, t2 = 0, t3 = 0;
    size_t tag_off = PROTO_HEADER_LEN + f_plen;
    if (f_plen >= PROTO_MIN_PAYLOAD_LEN && f_plen <= PROTO_MAX_PAYLOAD_LEN &&
        len >= tag_off + 4) {
        t0 = buf[tag_off + 0];
        t1 = buf[tag_off + 1];
        t2 = buf[tag_off + 2];
        t3 = buf[tag_off + 3];
    }

    uint16_t f_crc = (len >= 2) ? read_u16_le(&buf[len - 2]) : 0;

    printf("CSV_TX,%lu,%s,%s,%s,%02X%02X,%lu,%lu,%u,%u,%02X%02X%02X%02X,%02X%02X%02X%02X,0x%04X,%lld,%d\n",
           (unsigned long)s_pkt_idx,
           suite_name,
           case_type,
           expected_uav,
           (unsigned int)sof0, (unsigned int)sof1,
           (unsigned long)f_sess,
           (unsigned long)f_seq,
           (unsigned int)f_plen,
           (unsigned int)len,
           (unsigned int)c0, (unsigned int)c1, (unsigned int)c2, (unsigned int)c3,
           (unsigned int)t0, (unsigned int)t1, (unsigned int)t2, (unsigned int)t3,
           (unsigned int)f_crc,
           (long long)enc_us,
           sent ? 1 : 0);

    vTaskDelay(pdMS_TO_TICKS(TX_GAP_MS));
    return sent;
}

/* Ham gui 1 goi hop le, luu vao lich su Replay (5 goi gan nhat) */
static void send_one_valid(const char *suite_name,
                           uint32_t session_id,
                           uint32_t *seq_id,
                           uint8_t target_len)
{
    uint8_t plain[PROTO_MAX_PAYLOAD_LEN];
    uint8_t tx_buf[PROTO_MAX_FRAME_LEN];
    uint8_t plen = payload_build_demo(*seq_id, target_len, plain);
    size_t flen = 0;

    int64_t t0 = esp_timer_get_time();
    proto_err_t err = proto_encrypt_and_pack(AES_KEY, session_id, *seq_id,
                                             plain, plen, tx_buf, sizeof(tx_buf), &flen);
    int64_t enc_us = esp_timer_get_time() - t0;

    if (err == PROTO_OK) {
        if (send_and_log_csv(suite_name, "VALID_CMD", "OK", tx_buf, flen, enc_us)) {
            /* Luu vao hang doi lich su 5 goi hop le gan nhat */
            size_t slot = s_hist_count % REPLAY_HIST_SIZE;
            memcpy(s_hist[slot].buf, tx_buf, flen);
            s_hist[slot].len = flen;
            s_hist_count++;
        }
    }
    (*seq_id)++;
}

/*
 * [SUITE 1] REPLAY ATTACK DA DANG (20 hop le xen ke + 100 ca Replay = 120 goi):
 *   - Moi 5 goi Replay xen 1 goi hop le moi -> kiem chung goi that & goi gia tron lan nhau!
 *   - 3 kieu Replay: phat lai goi gan nhat (seq-1), goi cu hon (seq-2..5), va goi cua phien cu (sess-1).
 */
static void run_suite_replay(uint32_t session_id, uint32_t *seq_id)
{
    ESP_LOGI(TAG, "=== SUITE 1: REPLAY DA DANG (20 hop le + 100 Replay) ===");
    /* Gui truoc 5 goi hop le dau tien de nap lich su 5 goi */
    for (int k = 0; k < 5; k++) {
        send_one_valid("S1_REPLAY", session_id, seq_id, TEST_SIZES[k % TEST_SIZE_COUNT]);
    }

    uint8_t plain[PROTO_MAX_PAYLOAD_LEN];
    uint8_t old_sess_buf[PROTO_MAX_FRAME_LEN];
    size_t old_sess_len = 0;
    uint32_t old_sess_id = (session_id > 1) ? (session_id - 1) : 0;

    for (uint32_t i = 0; i < 100; i++) {
        /* Xen ke them 15 goi hop le trong qua trinh ban 100 ca Replay */
        if (i > 0 && (i % 7 == 0) && (i / 7 <= 15)) {
            send_one_valid("S1_REPLAY", session_id, seq_id, TEST_SIZES[i % TEST_SIZE_COUNT]);
        }

        if (i % 3 == 0) {
            /* Kieu 1A: Phat lai goi hop le gan nhat */
            size_t latest = (s_hist_count - 1) % REPLAY_HIST_SIZE;
            send_and_log_csv("S1_REPLAY", "REPLAY_LAST_SEQ", "REPLAY_DETECTED",
                             s_hist[latest].buf, s_hist[latest].len, 0);
        } else if (i % 3 == 1) {
            /* Kieu 1B: Phat lai goi cu hon trong lich su (cach 2..5 goi) */
            size_t older = (s_hist_count - 1 - (1 + (i % 4))) % REPLAY_HIST_SIZE;
            send_and_log_csv("S1_REPLAY", "REPLAY_OLDER_SEQ", "REPLAY_DETECTED",
                             s_hist[older].buf, s_hist[older].len, 0);
        } else {
            /* Kieu 1C: Phat lai goi hop le duoc ma hoa bang SessionID cu (sess - 1) */
            uint8_t tlen = TEST_SIZES[i % TEST_SIZE_COUNT];
            uint8_t plen = payload_build_demo(i + 1, tlen, plain);
            int64_t t0 = esp_timer_get_time();
            proto_encrypt_and_pack(AES_KEY, old_sess_id, i + 1, plain, plen,
                                   old_sess_buf, sizeof(old_sess_buf), &old_sess_len);
            int64_t enc_us = esp_timer_get_time() - t0;
            send_and_log_csv("S1_REPLAY", "REPLAY_OLD_SESSION", "REPLAY_DETECTED",
                             old_sess_buf, old_sess_len, enc_us);
        }
    }
    /* Gui them goi hop le de du 20 goi hop le trong Suite 1 */
    send_one_valid("S1_REPLAY", session_id, seq_id, 64);
}

/*
 * [SUITE 2] LOI DUONG TRUYEN / CRC DA DANG (20 hop le xen ke + 100 ca CRC loi = 120 goi):
 *   - 25 ca: Dao 1 bit trong Ciphertext
 *   - 25 ca: Nhieu chum 3 byte lien tiep trong Ciphertext
 *   - 25 ca: Nhieu 1 bit ngay trong GCM Tag
 *   - 25 ca: Nhieu 1 bit ngay trong Header hoac 2 byte CRC-16
 */
static void run_suite_crc(uint32_t session_id, uint32_t *seq_id)
{
    ESP_LOGI(TAG, "=== SUITE 2: CRC ERROR DA DANG (20 hop le + 100 loi CRC) ===");
    uint8_t plain[PROTO_MAX_PAYLOAD_LEN];
    uint8_t tx_buf[PROTO_MAX_FRAME_LEN];

    for (uint32_t i = 0; i < 100; i++) {
        if (i % 5 == 0) {
            send_one_valid("S2_CRC", session_id, seq_id, TEST_SIZES[(i / 5) % TEST_SIZE_COUNT]);
        }

        uint8_t tlen = TEST_SIZES[i % TEST_SIZE_COUNT];
        uint8_t plen = payload_build_demo(*seq_id, tlen, plain);
        size_t flen = 0;

        int64_t t0 = esp_timer_get_time();
        proto_encrypt_and_pack(AES_KEY, session_id, *seq_id, plain, plen, tx_buf, sizeof(tx_buf), &flen);
        int64_t enc_us = esp_timer_get_time() - t0;

        const char *ctype = "CRC_1BIT_CIPHER";
        if (i % 4 == 0) {
            tx_buf[PROTO_HEADER_LEN + (i % plen)] ^= 0x01;
            ctype = "CRC_1BIT_CIPHER";
        } else if (i % 4 == 1) {
            size_t pos = PROTO_HEADER_LEN + (i % (plen - 3));
            tx_buf[pos] ^= 0xAA;
            tx_buf[pos + 1] ^= 0x55;
            tx_buf[pos + 2] ^= 0xFF;
            ctype = "CRC_BURST_3BYTE";
        } else if (i % 4 == 2) {
            size_t tag_pos = PROTO_HEADER_LEN + plen + (i % PROTO_TAG_LEN);
            tx_buf[tag_pos] ^= 0x04;
            ctype = "CRC_1BIT_TAG";
        } else {
            tx_buf[flen - 1] ^= 0x80; /* Dao bit ngay trong CRC-16 */
            ctype = "CRC_CORRUPT_CHECKSUM";
        }

        send_and_log_csv("S2_CRC", ctype, "CRC_ERROR", tx_buf, flen, enc_us);
        (*seq_id)++;
    }
}

/*
 * [SUITE 3] GIA MAO / SUA GOI GIU CRC DUNG & SAI KHOA (20 hop le + 100 ca AUTH_FAILED = 120 goi):
 *   - 25 ca: Sua Ciphertext + tinh lai CRC dung
 *   - 25 ca: Sua Header AAD (SeqID + 500) + tinh lai CRC dung
 *   - 25 ca: Sua 1 bit trong GCM Tag + tinh lai CRC dung
 *   - 25 ca: Ma hoa bang khoa AES sai 1 bit (vi tri bit sai thay doi theo i)
 */
static void run_suite_auth(uint32_t session_id, uint32_t *seq_id)
{
    ESP_LOGI(TAG, "=== SUITE 3: AUTH / AEAD DA DANG (20 hop le + 100 ca AUTH_FAILED) ===");
    uint8_t plain[PROTO_MAX_PAYLOAD_LEN];
    uint8_t tx_buf[PROTO_MAX_FRAME_LEN];
    uint8_t wrong_key[PROTO_AES_KEY_LEN];

    for (uint32_t i = 0; i < 100; i++) {
        if (i % 5 == 0) {
            send_one_valid("S3_AUTH", session_id, seq_id, TEST_SIZES[(i / 5) % TEST_SIZE_COUNT]);
        }

        uint8_t tlen = TEST_SIZES[i % TEST_SIZE_COUNT];
        uint8_t plen = payload_build_demo(*seq_id, tlen, plain);
        size_t flen = 0;
        int64_t enc_us = 0;
        const char *ctype = "AUTH_TAMPER_CIPHER";

        if (i % 4 == 3) {
            /* 25 ca: Sai khoa AES (dao 1 bit tai vi tri khac nhau trong 16 byte khoa) */
            memcpy(wrong_key, AES_KEY, PROTO_AES_KEY_LEN);
            wrong_key[i % PROTO_AES_KEY_LEN] ^= (uint8_t)(1U << (i % 8));
            int64_t t0 = esp_timer_get_time();
            proto_encrypt_and_pack(wrong_key, session_id, *seq_id, plain, plen, tx_buf, sizeof(tx_buf), &flen);
            enc_us = esp_timer_get_time() - t0;
            ctype = "AUTH_WRONG_KEY";
        } else {
            int64_t t0 = esp_timer_get_time();
            proto_encrypt_and_pack(AES_KEY, session_id, *seq_id, plain, plen, tx_buf, sizeof(tx_buf), &flen);
            enc_us = esp_timer_get_time() - t0;

            if (i % 4 == 0) {
                tx_buf[PROTO_HEADER_LEN + (i % plen)] ^= 0xFF;
                ctype = "AUTH_TAMPER_CIPHER";
            } else if (i % 4 == 1) {
                write_u32_le(&tx_buf[6], (*seq_id) + 500);
                ctype = "AUTH_TAMPER_AAD_SEQ";
            } else {
                size_t tag_pos = PROTO_HEADER_LEN + plen + (i % PROTO_TAG_LEN);
                tx_buf[tag_pos] ^= 0x01;
                ctype = "AUTH_TAMPER_TAG";
            }
            /* Tinh lai CRC-16 moi khop hoan toan de lua Lop 1! */
            update_valid_crc(tx_buf, flen);
        }

        send_and_log_csv("S3_AUTH", ctype, "AUTH_FAILED", tx_buf, flen, enc_us);
        (*seq_id)++;
    }
}

/*
 * [SUITE 4] KHUNG SAI DINH DANG / INVALID FRAME (20 hop le + 80 ca loi khung = 100 goi):
 *   - 20 ca: Sai SOF (0xFF 0x55 thay vi 0xAA 0x55) -> BAD_SOF
 *   - 20 ca: Payload Len ngoai nguong 16..128 (len=8 hoac len=200) -> BAD_LENGTH
 *   - 20 ca: Khung bi cat cut thieu 6 byte cuoi -> BAD_LENGTH
 *   - 20 ca: Khung bi thua 4 byte rac o cuoi -> BAD_LENGTH
 */
static void run_suite_invalid_frame(uint32_t session_id, uint32_t *seq_id)
{
    ESP_LOGI(TAG, "=== SUITE 4: INVALID FRAME DA DANG (20 hop le + 80 loi khung) ===");
    uint8_t plain[PROTO_MAX_PAYLOAD_LEN];
    uint8_t tx_buf[MAX_PACKET_LEN];

    for (uint32_t i = 0; i < 80; i++) {
        if (i % 4 == 0) {
            send_one_valid("S4_FRAME", session_id, seq_id, TEST_SIZES[(i / 4) % TEST_SIZE_COUNT]);
        }

        uint8_t tlen = TEST_SIZES[i % TEST_SIZE_COUNT];
        uint8_t plen = payload_build_demo(*seq_id, tlen, plain);
        size_t flen = 0;

        int64_t t0 = esp_timer_get_time();
        proto_encrypt_and_pack(AES_KEY, session_id, *seq_id, plain, plen, tx_buf, sizeof(tx_buf), &flen);
        int64_t enc_us = esp_timer_get_time() - t0;

        const char *ctype = "FRAME_BAD_SOF";
        const char *exp = "BAD_SOF";
        size_t send_len = flen;

        if (i % 4 == 0) {
            tx_buf[0] = 0xFF; /* Sai SOF */
            ctype = "FRAME_BAD_SOF";
            exp = "BAD_SOF";
        } else if (i % 4 == 1) {
            tx_buf[10] = (i % 8 == 1) ? 8 : 200; /* Payload Len < 16 hoac > 128 */
            ctype = "FRAME_LEN_OUT_OF_RANGE";
            exp = "BAD_LENGTH";
        } else if (i % 4 == 2) {
            send_len = flen - 6; /* Cat cut khung thieu 6 byte */
            ctype = "FRAME_TRUNCATED";
            exp = "BAD_LENGTH";
        } else {
            tx_buf[flen] = 0xDE;
            tx_buf[flen + 1] = 0xAD;
            tx_buf[flen + 2] = 0xBE;
            tx_buf[flen + 3] = 0xEF;
            send_len = flen + 4; /* Thua 4 byte rac */
            ctype = "FRAME_OVERSIZED";
            exp = "BAD_LENGTH";
        }

        send_and_log_csv("S4_FRAME", ctype, exp, tx_buf, send_len, enc_us);
        (*seq_id)++;
    }
}

void app_main(void)
{
    ESP_LOGI(TAG, "=== GROUND STATION (ESP32-S3) - GIAI DOAN 4 (CHI TIET TUNG FRAME CSV) ===");
    init_wifi_and_espnow();
    uint32_t session_id = load_and_increment_session_id();
    ESP_LOGI(TAG, "SessionID (NVS) = %lu | Channel = %d | Cho 3 giay truoc khi bat dau...",
             (unsigned long)session_id, WIFI_CHANNEL);
    vTaskDelay(pdMS_TO_TICKS(3000));

    /* In dong tieu de CSV phia gui */
    printf("CSV_TX_HEADER,pkt_idx,suite,case_type,expected_uav,sof_hex,session_id,seq_id,payload_len,frame_len,cipher4_hex,tag4_hex,crc16_hex,enc_us,tx_cb_ok\n");

    uint32_t seq_id = 1;
    run_suite_replay(session_id, &seq_id);
    vTaskDelay(pdMS_TO_TICKS(SUITE_PAUSE_MS));

    run_suite_crc(session_id, &seq_id);
    vTaskDelay(pdMS_TO_TICKS(SUITE_PAUSE_MS));

    run_suite_auth(session_id, &seq_id);
    vTaskDelay(pdMS_TO_TICKS(SUITE_PAUSE_MS));

    run_suite_invalid_frame(session_id, &seq_id);

    ESP_LOGI(TAG, "=== HOAN THANH TOAN BO 460 GOI KIEM THU CHI TIET (SessionID=%lu) ===",
             (unsigned long)session_id);

    while (1) {
        vTaskDelay(pdMS_TO_TICKS(5000));
    }
}
