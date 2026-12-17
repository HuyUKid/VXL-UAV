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
#include "freertos/task.h"
#include "link_config.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "payload_handler.h"
#include "proto_bench_modes.h"
#include "proto_crypto.h"
#include "proto_frame.h"

static const char *TAG = "UAV_UAV2_TEST";

static proto_bench_ctx_t g_bench_ctx;

static const uint8_t GS_MAC[MAC_ADDR_LEN] = GS_MAC_ADDR;
static const uint8_t AES_KEY[PROTO_AES_KEY_LEN] = PROTO_AES_PSK_INIT;

typedef struct {
    uint8_t src_mac[MAC_ADDR_LEN];
    uint8_t data[MAX_PACKET_LEN];
    size_t  len;
} rx_packet_t;

static QueueHandle_t g_rx_queue = NULL;

static void on_data_recv(const esp_now_recv_info_t *info, const uint8_t *data, int data_len)
{
    if (g_rx_queue == NULL || info == NULL || data == NULL || data_len <= 0 || data_len > MAX_PACKET_LEN) {
        return;
    }

    rx_packet_t pkt = {0};
    memcpy(pkt.src_mac, info->src_addr, MAC_ADDR_LEN);
    memcpy(pkt.data, data, (size_t)data_len);
    pkt.len = (size_t)data_len;

    xQueueSend(g_rx_queue, &pkt, 0);
}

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

/* Gui goi phan hoi 12 byte bao thoi gian xu ly & ma ket qua ve Ground Station */
static void send_echo(uint32_t seq_id, uint32_t proc_us, uint8_t status_code)
{
    uint8_t echo[LINK_ECHO_LEN] = {0};
    echo[0]  = LINK_ECHO_MAGIC_0;
    echo[1]  = LINK_ECHO_MAGIC_1;
    proto_write_u32_le(&echo[2], seq_id);
    proto_write_u32_le(&echo[6], proc_us);
    echo[10] = status_code;
    echo[11] = 0;

    (void)esp_now_send(GS_MAC, echo, sizeof(echo));
}

typedef struct {
    uint32_t free_heap;
    uint32_t min_free_heap;
    uint32_t largest_block;
    uint32_t stack_hwm_b;
} uav_ram_snapshot_t;

static uav_ram_snapshot_t capture_uav_ram(void)
{
    uav_ram_snapshot_t s = {
        .free_heap     = esp_get_free_heap_size(),
        .min_free_heap = esp_get_minimum_free_heap_size(),
        .largest_block = (uint32_t)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT),
        .stack_hwm_b   = (uint32_t)uxTaskGetStackHighWaterMark(NULL),
    };
    return s;
}

static void print_uav_ram(const char *stage, const uav_ram_snapshot_t *s)
{
    printf("RAM_STAT,UAV,%s,%lu,%lu,%lu,%lu\n",
           stage,
           (unsigned long)s->free_heap,
           (unsigned long)s->min_free_heap,
           (unsigned long)s->largest_block,
           (unsigned long)s->stack_hwm_b);
}

void app_main(void)
{
    uav_ram_snapshot_t ram_boot = capture_uav_ram();
    ESP_LOGI(TAG, "=== UAV SIMULATOR (ESP32) - NHAN VA KIEM TRA 4 LOP BAO MAT ===");
    init_wifi_and_espnow();
    payload_handler_init();

    ESP_ERROR_CHECK(proto_bench_init(&g_bench_ctx, AES_KEY) == PROTO_OK ? ESP_OK : ESP_FAIL);
    bool self_ok = proto_bench_self_test(&g_bench_ctx);
    uav_ram_snapshot_t ram_after_wifi = capture_uav_ram();

    proto_replay_state_t replay_state = {
        .last_session_id = load_last_session_id(),
        .last_seq_id     = 0
    };

    ESP_LOGI(TAG, "ESP-NOW san sang (Channel %d) | Last SessionID = %lu",
             WIFI_CHANNEL, (unsigned long)replay_state.last_session_id);
    printf("CSV_UAV_HEADER,rx_idx,seq_id,proc_us,status_code\n");
    printf("BENCH_SELFTEST,UAV,%s\n", self_ok ? "PASS" : "FAIL");
    ESP_ERROR_CHECK(self_ok ? ESP_OK : ESP_FAIL);
    print_uav_ram("BOOT", &ram_boot);
    print_uav_ram("AFTER_WIFI_CRYPTO", &ram_after_wifi);

    rx_packet_t   pkt;
    proto_frame_t plain_frame;
    uint32_t      rx_idx = 0;
    int64_t       last_ok_us = 0;
    uint32_t      last_ok_sess = 0;
    uint32_t      last_ok_seq = 0;
    bool          led_active = false;

    while (true) {
        if (xQueueReceive(g_rx_queue, &pkt, pdMS_TO_TICKS(100)) != pdTRUE) {
            if (led_active && (esp_timer_get_time() - last_ok_us) > 300000) {
                payload_led_set_off();
                led_active = false;
            }
            continue;
        }
        if (memcmp(pkt.src_mac, GS_MAC, MAC_ADDR_LEN) != 0) {
            continue;
        }

        rx_idx++;
        bool new_session = false;
        uint32_t raw_seq = (pkt.len >= 10) ? proto_read_u32_le(&pkt.data[6]) : 0;
        proto_bench_mode_t rx_mode = (raw_seq >= 10000U && raw_seq < 50000U)
                                     ? (proto_bench_mode_t)((raw_seq / 10000U) - 1U)
                                     : PROTO_MODE_HW_C;

        int64_t t0 = esp_timer_get_time();
        proto_err_t err = proto_bench_unpack_and_decrypt(&g_bench_ctx,
                                                         rx_mode,
                                                         pkt.data, pkt.len,
                                                         &replay_state,
                                                         &plain_frame,
                                                         &new_session);
        int64_t t1 = esp_timer_get_time();
        uint32_t proc_us = (uint32_t)(t1 - t0);

        uint32_t echo_seq = (err == PROTO_OK)
                            ? plain_frame.seq_id
                            : ((pkt.len >= 10) ? proto_read_u32_le(&pkt.data[6]) : 0);

        /* Gui phan hoi NGAY lap tuc de do RTT chinh xac */
        send_echo(echo_seq, proc_us, (uint8_t)err);

        if (err == PROTO_OK) {
            if (new_session) {
                save_last_session_id(plain_frame.session_id);
            }
            bool seq_gap = (plain_frame.session_id == last_ok_sess &&
                            last_ok_seq > 0 &&
                            plain_frame.seq_id > (last_ok_seq + 1U));
            last_ok_us = esp_timer_get_time();
            last_ok_sess = plain_frame.session_id;
            last_ok_seq = plain_frame.seq_id;
            led_active = true;

            payload_handle_data(plain_frame.session_id,
                                plain_frame.seq_id,
                                plain_frame.payload,
                                plain_frame.payload_len,
                                0);
            if (seq_gap) {
                payload_led_set_off();
            }
        } else if (led_active && (esp_timer_get_time() - last_ok_us) > 300000) {
            payload_led_set_off();
            led_active = false;
        }

        printf("CSV_UAV,%lu,%lu,%lu,%u\n",
               (unsigned long)rx_idx,
               (unsigned long)echo_seq,
               (unsigned long)proc_us,
               (unsigned int)err);

        if (rx_idx == 202U || rx_idx == 502U || rx_idx == 572U || rx_idx == 872U) {
            uav_ram_snapshot_t ram_now = capture_uav_ram();
            const char *st = (rx_idx == 202U) ? "AFTER_VALID"
                           : ((rx_idx == 502U) ? "AFTER_500"
                           : ((rx_idx == 572U) ? "AFTER_LIMIT" : "AFTER_ALL"));
            print_uav_ram(st, &ram_now);
        }
    }
}
