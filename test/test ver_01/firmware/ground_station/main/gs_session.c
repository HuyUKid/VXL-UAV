#include "gs_session.h"

#include "esp_err.h"
#include "nvs.h"

bool gs_session_start(uint32_t *session_id)
{
    nvs_handle_t handle;
    uint32_t previous_session = 0;

    ESP_ERROR_CHECK(nvs_open("week8_gs", NVS_READWRITE, &handle));

    esp_err_t err = nvs_get_u32(handle, "session_id", &previous_session);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        previous_session = 0;
    } else {
        ESP_ERROR_CHECK(err);
    }

    if (previous_session == UINT32_MAX) {
        nvs_close(handle);
        return false;
    }

    uint32_t next_session = previous_session + 1;
    ESP_ERROR_CHECK(nvs_set_u32(handle, "session_id", next_session));
    ESP_ERROR_CHECK(nvs_commit(handle));
    nvs_close(handle);

    *session_id = next_session;
    return true;
}
