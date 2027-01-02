#include "esp_system.h"
#include "gs_session.h"
#include "local_case.h"
#include "nvs.h"
#include "nvs_flash.h"

enum { SIZE = 16, CASES_PER_GROUP = 50 };

void app_main(void)
{
    ESP_ERROR_CHECK(nvs_flash_init());
    uint32_t session;
    if (!gs_session_start(&session) || session == UINT32_MAX) {
        puts("TEST8_ERROR,session_unavailable");
        finish_test(2, 0);
        return;
    }

    nvs_handle_t storage;
    ESP_ERROR_CHECK(nvs_open("test8_replay", NVS_READWRITE, &storage));
    uint32_t previous;
    const esp_err_t loaded = nvs_get_u32(storage, "previous", &previous);
    uint8_t frame[PROTO_FRAME_MAX];
    if (loaded == ESP_ERR_NVS_NOT_FOUND) {
        if (!build_fixture(frame, session, 1, SIZE)) {
            nvs_close(storage);
            puts("TEST8_ERROR,initial_fixture");
            finish_test(2, 0);
            return;
        }
        ESP_ERROR_CHECK(nvs_set_u32(storage, "previous", session));
        ESP_ERROR_CHECK(nvs_commit(storage));
        nvs_close(storage);
        printf("TEST8_REBOOT,%" PRIu32 "\n", session);
        fflush(stdout);
        esp_restart();
    }
    ESP_ERROR_CHECK(loaded);
    ESP_ERROR_CHECK(nvs_erase_key(storage, "previous"));
    ESP_ERROR_CHECK(nvs_commit(storage));
    nvs_close(storage);
    printf("TEST8_SESSIONS,%" PRIu32 ",%" PRIu32 "\n", previous, session);
    if (previous == 0 || session - 1 != previous) {
        puts("TEST8_ERROR,session_not_incremented");
        finish_test(2, 0);
        return;
    }

    replay_state_t receiver = {.session = previous};
    unsigned passed = 0;
    for (unsigned i = 1; i <= CASES_PER_GROUP; ++i) {
        // A higher sequence in the previous session still fails after reboot.
        const bool valid = build_fixture(frame, previous, i + 1, SIZE);
        passed += check_rejection("old_session", i, frame, SIZE, &receiver, FRAME_REPLAY, valid);
    }

    for (unsigned i = 1; i <= CASES_PER_GROUP; ++i) {
        received_frame_t decoded;
        bool accepted = build_fixture(frame, session, i, SIZE) &&
                        parse_frame(frame, SIZE + PROTO_OVERHEAD, fixture_key,
                                    &receiver, &decoded) == FRAME_OK;
        if (accepted) {
            receiver = (replay_state_t){decoded.session, decoded.seq, true};
        }
        passed += check_rejection("same_session", i, frame, SIZE, &receiver, FRAME_REPLAY, accepted);
    }
    finish_test(2, passed);
}
