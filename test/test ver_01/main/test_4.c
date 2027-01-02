#include "local_case.h"

enum { SIZE = 32, CASES_PER_GROUP = 50, SEQ_OFFSET = 6 };

static bool aad_rejected_with_original_nonce(const uint8_t *frame, uint32_t original_seq)
{
    uint8_t nonce[PROTO_CRYPTO_NONCE_SIZE];
    memcpy(nonce, frame + 2, 4);
    write_u32(nonce + 4, original_seq);
    memcpy(nonce + 8, "UAV2", 4);
    const uint8_t *ciphertext = frame + PROTO_HEADER_SIZE;
    const uint8_t *tag = ciphertext + SIZE;
    uint8_t header[PROTO_HEADER_SIZE], decoded[SIZE];
    memcpy(header, frame, sizeof(header));
    write_u32(header + SEQ_OFFSET, original_seq);

    return proto_crypto_decrypt(fixture_key, nonce, header, sizeof(header), ciphertext,
                                SIZE, tag, decoded) == 0 &&
           proto_crypto_decrypt(fixture_key, nonce, frame, sizeof(header), ciphertext,
                                SIZE, tag, decoded) != 0;
}

void app_main(void)
{
    const replay_state_t receiver = {.session = 1, .active = true};
    uint8_t frame[PROTO_FRAME_MAX];
    unsigned passed = 0, aad_passed = 0;
    for (unsigned i = 0; i < 2 * CASES_PER_GROUP; ++i) {
        const bool header_case = i >= CASES_PER_GROUP;
        const uint32_t seq = i + 1;
        bool valid = build_fixture(frame, 1, seq, SIZE);
        if (valid) {
            if (header_case) {
                write_u32(frame + SEQ_OFFSET, seq + 100);
                const bool aad_ok = aad_rejected_with_original_nonce(frame, seq);
                aad_passed += aad_ok;
                valid = aad_ok;
            } else {
                frame[PROTO_HEADER_SIZE + i % SIZE] ^= (uint8_t)(1u << (i % 8));
            }
            const size_t end = SIZE + PROTO_OVERHEAD - 2;
            const uint16_t crc = crc16(frame, end);
            frame[end] = (uint8_t)crc;
            frame[end + 1] = (uint8_t)(crc >> 8);
        }
        passed += check_rejection(header_case ? "seq_plus_100" : "ciphertext", i + 1,
                                  frame, SIZE, &receiver, FRAME_GCM_FAILED, valid);
    }
    printf("TEST8_AAD,%u,%d\n", aad_passed, CASES_PER_GROUP);
    finish_test(4, passed);
}
