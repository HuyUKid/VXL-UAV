#pragma once

#include <stddef.h>
#include <stdint.h>

#define PROTO_CRYPTO_KEY_SIZE 16
#define PROTO_CRYPTO_NONCE_SIZE 12
#define PROTO_CRYPTO_TAG_SIZE 16

/* Output buffers must hold len bytes. AAD may be NULL when aad_len is zero. */
int proto_crypto_encrypt(const uint8_t key[PROTO_CRYPTO_KEY_SIZE],
                         const uint8_t nonce[PROTO_CRYPTO_NONCE_SIZE],
                         const uint8_t *aad, size_t aad_len,
                         const uint8_t *plaintext, size_t len,
                         uint8_t *ciphertext,
                         uint8_t tag[PROTO_CRYPTO_TAG_SIZE]);

/* Returns zero on success. Use plaintext only after successful authentication. */
int proto_crypto_decrypt(const uint8_t key[PROTO_CRYPTO_KEY_SIZE],
                         const uint8_t nonce[PROTO_CRYPTO_NONCE_SIZE],
                         const uint8_t *aad, size_t aad_len,
                         const uint8_t *ciphertext, size_t len,
                         const uint8_t tag[PROTO_CRYPTO_TAG_SIZE],
                         uint8_t *plaintext);
