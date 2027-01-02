#include <stdio.h>
#include "nvs.h"
#include "esp_timer.h"
#include <stdint.h>
#include "esp_err.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "nvs_flash.h"
#include "esp_netif.h"
#include "esp_event.h"
#include "esp_wifi.h"
#include "esp_now.h"
#include "uav_link.h"
#include "../../../../../secure_proto/link_key.local.h"

#define WIFI_CHANNEL 1

void app_main(void)
{
    test_metrics("UAV", "startup");
    int64_t initialized_at = esp_timer_get_time();
    uint8_t mac[6];

    ESP_ERROR_CHECK(esp_read_mac(mac, ESP_MAC_WIFI_STA));
    ESP_LOGI("UAV", "UAV_MAC: " MACSTR, MAC2STR(mac));
    ESP_ERROR_CHECK(nvs_flash_init());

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

    nvs_handle_t storage;
    ESP_ERROR_CHECK(nvs_open("uav_rx", NVS_READWRITE, &storage));
    replay_state_t replay = {0};
    esp_err_t loaded = nvs_get_u32(storage, "session_id", &replay.session);
    if (loaded != ESP_ERR_NVS_NOT_FOUND) {
        ESP_ERROR_CHECK(loaded);
    }
    printf("TEST_INIT,UAV,%lld\n", (long long)(esp_timer_get_time() - initialized_at));
    test_local("UAV");
    uav_link_init(gs.peer_addr);
    test_metrics("UAV", "link_ready");
    puts("TEST_READY,UAV");

    unsigned count = 0;
    while (1) {
        uav_packet_t packet;
        if (!uav_link_receive(&packet)) {
            continue;
        }
        int64_t start = esp_timer_get_time();
        received_frame_t frame;
        frame_status_t status = parse_frame(packet.bytes, packet.len, link_key, &replay, &frame);
        if (status == FRAME_OK && frame.session > replay.session) {
            esp_err_t error = nvs_set_u32(storage, "session_id", frame.session);
            if (error == ESP_OK) {
                error = nvs_commit(storage);
            }
            if (error != ESP_OK) {
                status = FRAME_STORAGE_ERROR;
            }
        }
        if (status == FRAME_OK) {
            replay = (replay_state_t){frame.session, frame.seq, true};
        }
        uint32_t queued = (uint32_t)(start - packet.arrival);
        uint32_t processed = (uint32_t)(esp_timer_get_time() - start);
        esp_err_t echoed = uav_link_send_echo(gs.peer_addr, &packet, queued, processed, status);
        printf("TEST_RX,%lu,%lu,%d,%lu,%lu,%d,%d\n",
               (unsigned long)read_u32(packet.bytes + 2), (unsigned long)read_u32(packet.bytes + 6),
               status, (unsigned long)queued, (unsigned long)processed, packet.rssi, (int)echoed);
        ++count;
        if (count == 1 || count % 50 == 0 || packet.len == PROTO_FRAME_MAX) {
            test_metrics("UAV", "receiving");
        }
    }
}
