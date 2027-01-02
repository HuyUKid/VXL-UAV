#include "local_case.h"

void app_main(void)
{
    static const size_t sizes[] = {16, 32, 64, 128};
    const replay_state_t receiver = {0};
    uint8_t frame[PROTO_FRAME_MAX];
    unsigned passed = 0;
    for (unsigned i = 0; i < 100; ++i) {
        size_t size = sizes[i % 4];
        bool valid = build_fixture(frame, 1, i + 1, size);
        if (valid) {
            frame[PROTO_HEADER_SIZE + (i / 4) % size] ^= (uint8_t)(1u << (i / 4 % 8));
        }
        passed += check_rejection("crc", i + 1, frame, size, &receiver, FRAME_BAD_CRC, valid);
    }
    finish_test(3, passed);
}
