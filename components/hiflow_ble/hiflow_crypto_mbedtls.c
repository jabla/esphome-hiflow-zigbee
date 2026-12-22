/*
 * hiflow_crypto_mbedtls.c — PSA Crypto backend (ESP-IDF target firmware).
 *
 * Build with: -DHIFLOW_CRYPTO_BACKEND_MBEDTLS
 * ESP-IDF calls psa_crypto_init() at startup.
 *
 * This file is intentionally NOT compiled during host tests, but implements
 * the exact same hiflow_crypto.h contract as the OpenSSL backend so the frame
 * layer is byte-identical on target.
 */
#if defined(HIFLOW_CRYPTO_BACKEND_MBEDTLS)

#include "hiflow_crypto.h"

#include <string.h>

#include <psa/crypto.h>

#define AES_BLOCK 16u

int hiflow_crypto_sha256(const uint8_t *in, size_t len,
                         uint8_t out[HIFLOW_CRYPTO_SHA256_LEN])
{
    size_t n;

    return (psa_hash_compute(PSA_ALG_SHA_256, in, len, out,
                             HIFLOW_CRYPTO_SHA256_LEN, &n) == PSA_SUCCESS &&
            n == HIFLOW_CRYPTO_SHA256_LEN)
               ? HIFLOW_CRYPTO_OK
               : HIFLOW_CRYPTO_FAIL;
}

/* Volatile key, the caller destroys it. */
static psa_status_t import_aes128(const uint8_t key[HIFLOW_CRYPTO_KEY_LEN],
                                  psa_key_usage_t usage, psa_algorithm_t alg,
                                  psa_key_id_t *id)
{
    psa_key_attributes_t attr = PSA_KEY_ATTRIBUTES_INIT;

    psa_set_key_type(&attr, PSA_KEY_TYPE_AES);
    psa_set_key_bits(&attr, 128);
    psa_set_key_usage_flags(&attr, usage);
    psa_set_key_algorithm(&attr, alg);
    return psa_import_key(&attr, key, HIFLOW_CRYPTO_KEY_LEN, id);
}

static int aes128_cbc(int encrypt, const uint8_t key[HIFLOW_CRYPTO_KEY_LEN],
                      const uint8_t iv[HIFLOW_CRYPTO_IV_LEN],
                      const uint8_t *in, size_t len, uint8_t *out)
{
    psa_cipher_operation_t op = PSA_CIPHER_OPERATION_INIT;
    psa_key_id_t id;
    psa_status_t st;
    uint8_t block[AES_BLOCK];
    size_t done = 0, n;

    if (len == 0 || (len % AES_BLOCK) != 0)
        return HIFLOW_CRYPTO_FAIL;
    st = import_aes128(key, encrypt ? PSA_KEY_USAGE_ENCRYPT : PSA_KEY_USAGE_DECRYPT,
                       PSA_ALG_CBC_NO_PADDING, &id);
    if (st != PSA_SUCCESS)
        return HIFLOW_CRYPTO_FAIL;

    st = encrypt ? psa_cipher_encrypt_setup(&op, id, PSA_ALG_CBC_NO_PADDING)
                 : psa_cipher_decrypt_setup(&op, id, PSA_ALG_CBC_NO_PADDING);
    if (st == PSA_SUCCESS)
        st = psa_cipher_set_iv(&op, iv, HIFLOW_CRYPTO_IV_LEN);
    /* in and out may alias, ESP-IDF's PSA takes no overlapping buffers
     * (MBEDTLS_PSA_ASSUME_EXCLUSIVE_BUFFERS): copy block by block. */
    for (size_t i = 0; st == PSA_SUCCESS && i < len; i += AES_BLOCK) {
        memcpy(block, in + i, AES_BLOCK);
        st = psa_cipher_update(&op, block, AES_BLOCK, out + done, len - done, &n);
        if (st == PSA_SUCCESS)
            done += n;
    }
    if (st == PSA_SUCCESS)
        st = psa_cipher_finish(&op, out + done, len - done, &n);
    if (st == PSA_SUCCESS)
        done += n;
    psa_cipher_abort(&op);
    psa_destroy_key(id);

    return (st == PSA_SUCCESS && done == len) ? HIFLOW_CRYPTO_OK : HIFLOW_CRYPTO_FAIL;
}

int hiflow_crypto_aes128_cbc_encrypt(const uint8_t key[HIFLOW_CRYPTO_KEY_LEN],
                                     const uint8_t iv[HIFLOW_CRYPTO_IV_LEN],
                                     const uint8_t *in, size_t len,
                                     uint8_t *out)
{
    return aes128_cbc(1, key, iv, in, len, out);
}

int hiflow_crypto_aes128_cbc_decrypt(const uint8_t key[HIFLOW_CRYPTO_KEY_LEN],
                                     const uint8_t iv[HIFLOW_CRYPTO_IV_LEN],
                                     const uint8_t *in, size_t len,
                                     uint8_t *out)
{
    return aes128_cbc(0, key, iv, in, len, out);
}

/* Multi-part: the tag has its own buffer. */
int hiflow_crypto_aes128_gcm_encrypt(const uint8_t key[HIFLOW_CRYPTO_KEY_LEN],
                                     const uint8_t nonce[HIFLOW_CRYPTO_NONCE_LEN],
                                     const uint8_t *aad, size_t aad_len,
                                     const uint8_t *in, size_t len,
                                     uint8_t *out,
                                     uint8_t tag[HIFLOW_CRYPTO_TAG_LEN])
{
    psa_aead_operation_t op = PSA_AEAD_OPERATION_INIT;
    psa_key_id_t id;
    psa_status_t st;
    size_t n = 0, rest = 0, tag_len = 0;

    st = import_aes128(key, PSA_KEY_USAGE_ENCRYPT, PSA_ALG_GCM, &id);
    if (st != PSA_SUCCESS)
        return HIFLOW_CRYPTO_FAIL;

    st = psa_aead_encrypt_setup(&op, id, PSA_ALG_GCM);
    if (st == PSA_SUCCESS)
        st = psa_aead_set_nonce(&op, nonce, HIFLOW_CRYPTO_NONCE_LEN);
    if (st == PSA_SUCCESS)
        st = psa_aead_update_ad(&op, aad, aad_len);
    if (st == PSA_SUCCESS && len)  /* the ESP driver refuses an empty update with NULL */
        st = psa_aead_update(&op, in, len, out, len, &n);
    if (st == PSA_SUCCESS)
        st = psa_aead_finish(&op, out + n, len - n, &rest, tag,
                             HIFLOW_CRYPTO_TAG_LEN, &tag_len);
    psa_aead_abort(&op);
    psa_destroy_key(id);

    return (st == PSA_SUCCESS && n + rest == len && tag_len == HIFLOW_CRYPTO_TAG_LEN)
               ? HIFLOW_CRYPTO_OK
               : HIFLOW_CRYPTO_FAIL;
}

int hiflow_crypto_aes128_gcm_decrypt(const uint8_t key[HIFLOW_CRYPTO_KEY_LEN],
                                     const uint8_t nonce[HIFLOW_CRYPTO_NONCE_LEN],
                                     const uint8_t *aad, size_t aad_len,
                                     const uint8_t *in, size_t len,
                                     const uint8_t tag[HIFLOW_CRYPTO_TAG_LEN],
                                     uint8_t *out)
{
    psa_aead_operation_t op = PSA_AEAD_OPERATION_INIT;
    psa_key_id_t id;
    psa_status_t st;
    size_t n = 0, rest = 0;

    st = import_aes128(key, PSA_KEY_USAGE_DECRYPT, PSA_ALG_GCM, &id);
    if (st != PSA_SUCCESS)
        return HIFLOW_CRYPTO_FAIL;

    st = psa_aead_decrypt_setup(&op, id, PSA_ALG_GCM);
    if (st == PSA_SUCCESS)
        st = psa_aead_set_nonce(&op, nonce, HIFLOW_CRYPTO_NONCE_LEN);
    if (st == PSA_SUCCESS)
        st = psa_aead_update_ad(&op, aad, aad_len);
    if (st == PSA_SUCCESS && len)  /* the ESP driver refuses an empty update with NULL */
        st = psa_aead_update(&op, in, len, out, len, &n);
    if (st == PSA_SUCCESS)
        st = psa_aead_verify(&op, out + n, len - n, &rest, tag,
                             HIFLOW_CRYPTO_TAG_LEN);
    psa_aead_abort(&op);
    psa_destroy_key(id);

    return (st == PSA_SUCCESS && n + rest == len) ? HIFLOW_CRYPTO_OK : HIFLOW_CRYPTO_FAIL;
}

#endif /* HIFLOW_CRYPTO_BACKEND_MBEDTLS */
