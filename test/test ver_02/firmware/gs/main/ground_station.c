#include "esp_log.h" //doclog
#include <stdint.h>
#include "esp_err.h" //check error
#include "esp_mac.h" //reading MAC macro
#include "nvs_flash.h" //flash memory
#include "esp_netif.h" // khởi tạo hạ tầng mạng esp-idf
#include "esp_event.h" //hệ thống sự kiện esp-idf
#include "esp_wifi.h"
#include "esp_now.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <stddef.h>
#include "proto_frame.h"
#include "gs_benchmark.h"
#include "gs_link.h"
#include "gs_session.h"
#include <string.h>
#include "proto_crypto.h"
#include "link_key.local.h"

#ifdef UAV_RAM_PROFILE
#include "ram_probe.h"
#endif

#define WIFI_CHANNEL 1

void app_main(void)
{
    // Allow the host to reopen USB Serial/JTAG after a physical reset.
    vTaskDelay(pdMS_TO_TICKS(2500));
    ESP_LOGI("GS", "Ground Station is running");

    uint8_t mac[6];
    ESP_ERROR_CHECK(esp_read_mac(mac, ESP_MAC_WIFI_STA));
    //ESP_LOGI("GS", "GS_MAC:%02X:%02X:%02X:%02X:%02X:%02X", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    ESP_LOGI("GS", "GS_MAC: " MACSTR, MAC2STR(mac));

    //NVS là Non-Volatile Storage, vùng lưu dữ liệu trong Flash, có thể giữ dữ liệu khi mất nguồn. 
    //Cấu hình Wi-Fi mặc định của ESP-IDF sử dụng NVS; sau này ta cũng sẽ học cách lưu mã phiên tại đây.
    ESP_ERROR_CHECK(nvs_flash_init()); 
    ESP_LOGI("GS", "NVS FLASH INITIALIZED");

    uint32_t session_id;
    if (!gs_session_start(&session_id)) {
        ESP_LOGE("GS", "Session ID limit reached");
        return;
    }

    ESP_LOGI("GS", "SESSION: %lu", (unsigned long)session_id);

#ifdef UAV_RAM_PROFILE
    ram_probe_checkpoint("BEFORE_WIFI");
#endif
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default()); // Tạo nơi tiếp nhận và phân phối sự kiện hệ thống, ví dụ sự kiện Wi-Fi
    wifi_init_config_t wifi_cfg = WIFI_INIT_CONFIG_DEFAULT(); //Cung cấp cấu hình khởi tạo Wifi mặc định của ESP-IDF
    ESP_ERROR_CHECK(esp_wifi_init(&wifi_cfg)); //Khởi tạo Wifi với cấu hình mặc định
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM)); //Lưu cấu hình Wifi trong RAM.
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_start());
    ESP_LOGI("GS", "WIFI STARTED");

    ESP_ERROR_CHECK(esp_wifi_set_channel(WIFI_CHANNEL, WIFI_SECOND_CHAN_NONE)); //Cấu hình kênh Wi-Fi, để ESP32 chỉ nghe trên kênh này. Nếu không, ESP32 sẽ tự động chuyển kênh khi phát hiện gói tin từ các kênh khác.
    ESP_ERROR_CHECK(esp_wifi_set_ps(WIFI_PS_NONE)); //Tắt chế độ tiết kiệm năng lượng của Wi-Fi, để tránh mất gói tin khi ESP32 đang ngủ.
    ESP_ERROR_CHECK(esp_now_init()); //Khởi tạo ESP-NOW, để ESP32 có thể gửi và nhận gói tin ESP-NOW.
    ESP_LOGI("GS", "ESPNOW_READY: channel=%d", WIFI_CHANNEL);

    esp_now_peer_info_t uav = {
        .peer_addr = {0x48, 0xAF, 0xF3, 0xDB, 0xAE, 0x98},
        .channel = WIFI_CHANNEL,
        .ifidx = WIFI_IF_STA,
        .encrypt = false,
    };

    ESP_ERROR_CHECK(esp_now_add_peer(&uav));
    ESP_LOGI("GS", "PEER_ADDED");

    gs_link_init(uav.peer_addr);
#ifdef UAV_RAM_PROFILE
    ram_probe_checkpoint("LINK_READY");
#endif
    gs_benchmark_run(uav.peer_addr, session_id, link_key);
}
