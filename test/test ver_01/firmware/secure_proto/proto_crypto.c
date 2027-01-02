#include "proto_crypto.h"

#include "mbedtls/gcm.h"

int proto_crypto_encrypt(const uint8_t key[PROTO_CRYPTO_KEY_SIZE],
                         const uint8_t nonce[PROTO_CRYPTO_NONCE_SIZE],
                         const uint8_t *aad, size_t aad_len,
                         const uint8_t *plaintext, size_t len,
                         uint8_t *ciphertext,
                         uint8_t tag[PROTO_CRYPTO_TAG_SIZE])
{
    mbedtls_gcm_context gcm;
    mbedtls_gcm_init(&gcm);

    int rc = mbedtls_gcm_setkey(&gcm, MBEDTLS_CIPHER_ID_AES, key,
                               PROTO_CRYPTO_KEY_SIZE * 8);
    if (rc == 0) {
        rc = mbedtls_gcm_crypt_and_tag(
            &gcm, MBEDTLS_GCM_ENCRYPT, len,
            nonce, PROTO_CRYPTO_NONCE_SIZE, aad, aad_len,
            plaintext, ciphertext, PROTO_CRYPTO_TAG_SIZE, tag);
    }

    mbedtls_gcm_free(&gcm);
    return rc;
}

int proto_crypto_decrypt(const uint8_t key[PROTO_CRYPTO_KEY_SIZE],
                         const uint8_t nonce[PROTO_CRYPTO_NONCE_SIZE],
                         const uint8_t *aad, size_t aad_len,
                         const uint8_t *ciphertext, size_t len,
                         const uint8_t tag[PROTO_CRYPTO_TAG_SIZE],
                         uint8_t *plaintext)
{
    mbedtls_gcm_context gcm;
    mbedtls_gcm_init(&gcm);

    int rc = mbedtls_gcm_setkey(&gcm, MBEDTLS_CIPHER_ID_AES, key,
                               PROTO_CRYPTO_KEY_SIZE * 8);
    if (rc == 0) {
        rc = mbedtls_gcm_auth_decrypt(
            &gcm, len, nonce, PROTO_CRYPTO_NONCE_SIZE, aad, aad_len,
            tag, PROTO_CRYPTO_TAG_SIZE, ciphertext, plaintext);
    }

    mbedtls_gcm_free(&gcm);
    return rc;
}
