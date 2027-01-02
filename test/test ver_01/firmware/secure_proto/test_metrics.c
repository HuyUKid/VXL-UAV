#include "proto_frame.h"
#include <stdio.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdkconfig.h"

void test_metrics(const char *node, const char *stage)
{
    const uint32_t caps = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
    printf("TEST_RAM,%s,%s,%zu,%zu,%zu,%zu,%u\n", node, stage,
           heap_caps_get_total_size(caps), heap_caps_get_free_size(caps),
           heap_caps_get_minimum_free_size(caps), heap_caps_get_largest_free_block(caps),
           (unsigned)uxTaskGetStackHighWaterMark(NULL));
}

static void check_protocol(void)
{
    static const uint8_t key[PROTO_CRYPTO_KEY_SIZE] = {0x51};
    static const uint8_t wrong_key[PROTO_CRYPTO_KEY_SIZE] = {0x52};
    static const size_t sizes[] = {16, 32, 64, 128};
    const replay_state_t fresh = {0};
    const replay_state_t rebooted = {.session = 1};
    const replay_state_t newer = {.session = 2, .active = true};
    const bool crc_vector = crc16((const uint8_t *)"123456789", 9) == 0x29B1;
    uint8_t body[128] = {1};
    uint8_t frame[PROTO_FRAME_MAX];
    received_frame_t decoded;
    unsigned valid = 0, replay = 0, crc = 0, auth = 0, length_check = 0;
    for (unsigned seq = 1; seq <= 100; ++seq) {
        size_t size = sizes[(seq - 1) % 4];
        size_t wire = size + PROTO_OVERHEAD;
        body[size - 1] = (uint8_t)seq;
        if (build_frame(frame, sizeof(frame), 1, seq, key, body, size) != FRAME_OK ||
            parse_frame(frame, wire, key, &fresh, &decoded) != FRAME_OK ||
            decoded.session != 1 || decoded.seq != seq || decoded.length != size ||
            memcmp(decoded.payload, body, size) != 0) {
            continue;
        }
        ++valid;
        const replay_state_t seen = {1, seq, true};
        replay += parse_frame(frame, wire, key, &seen, &decoded) == FRAME_REPLAY &&
                  parse_frame(frame, wire, key, &rebooted, &decoded) == FRAME_REPLAY &&
                  parse_frame(frame, wire, key, &newer, &decoded) == FRAME_REPLAY;
        uint8_t nonce[PROTO_CRYPTO_NONCE_SIZE], different_aad[PROTO_HEADER_SIZE];
        memcpy(nonce, frame + 2, 8);
        memcpy(nonce + 8, "UAV2", 4);
        memcpy(different_aad, frame, sizeof(different_aad));
        different_aad[0] ^= 1;
        auth += parse_frame(frame, wire, wrong_key, &fresh, &decoded) == FRAME_GCM_FAILED &&
                proto_crypto_decrypt(key, nonce, different_aad, sizeof(different_aad),
                                     frame + PROTO_HEADER_SIZE, size,
                                     frame + PROTO_HEADER_SIZE + size, decoded.payload) != 0;
        length_check += parse_frame(frame, wire - 1, key, &fresh, &decoded) == FRAME_BAD_LENGTH;
        frame[wire - 1] ^= (uint8_t)(1u << (seq % 8));
        crc += crc_vector && parse_frame(frame, wire, key, &fresh, &decoded) == FRAME_BAD_CRC;
    }
    printf("TEST_CHECK,frame_roundtrip,%u,100\n", valid);
    printf("TEST_CHECK,replay_policy,%u,100\n", replay);
    printf("TEST_CHECK,crc_integrity,%u,100\n", crc);
    printf("TEST_CHECK,gcm_authentication,%u,100\n", auth);
    printf("TEST_CHECK,frame_length,%u,100\n", length_check);
}

void test_local(const char *node)
{
#ifdef CONFIG_MBEDTLS_HARDWARE_AES
    const char *mode = "HW";
#else
    const char *mode = "SW";
#endif
    printf("TEST_META,%s,%s,%s,%s\n", node, mode, CONFIG_IDF_TARGET, esp_get_idf_version());
    check_protocol();

    static const uint8_t key[PROTO_CRYPTO_KEY_SIZE] = {0x61};
    static const uint8_t aad[PROTO_HEADER_SIZE] = {0xAA, 0x55};
    static const size_t sizes[] = {16, 32, 64, 128, PROTO_PAYLOAD_MAX};
    uint8_t nonce[PROTO_CRYPTO_NONCE_SIZE] = {0};
    uint8_t body[PROTO_PAYLOAD_MAX] = {1};
    uint8_t cipher[PROTO_PAYLOAD_MAX], plain[PROTO_PAYLOAD_MAX], tag[PROTO_CRYPTO_TAG_SIZE];
    for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); ++i) {
        nonce[4] = (uint8_t)i;
        size_t size = sizes[i];
        for (unsigned sample = 0; sample <= 50; ++sample) {
            write_u32(nonce, sample);
            int64_t start = esp_timer_get_time();
            int enc = proto_crypto_encrypt(key, nonce, aad, sizeof(aad), body, size, cipher, tag);
            int64_t encoded = esp_timer_get_time();
            int dec = enc ? enc : proto_crypto_decrypt(key, nonce, aad, sizeof(aad), cipher, size, tag, plain);
            int64_t end = esp_timer_get_time();
            if (sample) {
                printf("TEST_AES,%s,%zu,%u,%lld,%lld,%d\n", node, size, sample,
                       (long long)(encoded - start), (long long)(end - encoded),
                       !enc && !dec && memcmp(body, plain, size) == 0);
            }
        }
    }
    test_metrics(node, "after_crypto");
}
