#include "tkc/crypto.h"

#include <string.h>

#ifdef WITH_MBEDTLS
#include "tkc/mem.h"
#include "tkc/utils.h"
#include "mbedtls/md.h"
#include "mbedtls/gcm.h"
#include "mbedtls/entropy.h"
#include "mbedtls/ctr_drbg.h"

ret_t tk_crypto_random(uint8_t* out, uint32_t len) {
  mbedtls_entropy_context entropy;
  mbedtls_ctr_drbg_context drbg;
  const char* pers = "piGui crypto";
  int ret;
  if (out == NULL || len == 0) return RET_BAD_PARAMS;
  mbedtls_entropy_init(&entropy);
  mbedtls_ctr_drbg_init(&drbg);
  ret = mbedtls_ctr_drbg_seed(&drbg, mbedtls_entropy_func, &entropy,
                              (const unsigned char*)pers, strlen(pers));
  if (ret == 0) ret = mbedtls_ctr_drbg_random(&drbg, out, len);
  mbedtls_ctr_drbg_free(&drbg);
  mbedtls_entropy_free(&entropy);
  return ret == 0 ? RET_OK : RET_FAIL;
}

ret_t tk_crypto_hmac_sha256(const uint8_t* key, uint32_t key_len, const uint8_t* data,
                            uint32_t data_len, uint8_t out[32]) {
  const mbedtls_md_info_t* md;
  int ret;
  if (out == NULL || (key == NULL && key_len > 0)) return RET_BAD_PARAMS;
  md = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
  if (md == NULL) return RET_FAIL;
  ret = mbedtls_md_hmac(md, key == NULL ? (const unsigned char*)"" : key, key_len,
                        data == NULL ? (const unsigned char*)"" : data, data_len, out);
  return ret == 0 ? RET_OK : RET_FAIL;
}

ret_t tk_crypto_aes_gcm_encrypt(const uint8_t key[32], const uint8_t nonce[12], const uint8_t* aad,
                                uint32_t aad_len, const uint8_t* in, uint32_t in_len, uint8_t* out,
                                uint8_t tag[16]) {
  mbedtls_gcm_context gcm;
  int ret;
  if (key == NULL || nonce == NULL || out == NULL || tag == NULL) return RET_BAD_PARAMS;
  mbedtls_gcm_init(&gcm);
  ret = mbedtls_gcm_setkey(&gcm, MBEDTLS_CIPHER_ID_AES, key, 256);
  if (ret == 0) {
    ret = mbedtls_gcm_crypt_and_tag(&gcm, MBEDTLS_GCM_ENCRYPT, in_len, nonce, 12,
                                    aad == NULL ? (const unsigned char*)"" : aad, aad_len,
                                    in == NULL ? (const unsigned char*)"" : in, out, 16, tag);
  }
  mbedtls_gcm_free(&gcm);
  return ret == 0 ? RET_OK : RET_FAIL;
}

ret_t tk_crypto_aes_gcm_decrypt(const uint8_t key[32], const uint8_t nonce[12], const uint8_t* aad,
                                uint32_t aad_len, const uint8_t* in, uint32_t in_len,
                                const uint8_t tag[16], uint8_t* out) {
  mbedtls_gcm_context gcm;
  int ret;
  if (key == NULL || nonce == NULL || out == NULL || tag == NULL) return RET_BAD_PARAMS;
  mbedtls_gcm_init(&gcm);
  ret = mbedtls_gcm_setkey(&gcm, MBEDTLS_CIPHER_ID_AES, key, 256);
  if (ret == 0) {
    ret = mbedtls_gcm_auth_decrypt(&gcm, in_len, nonce, 12,
                                   aad == NULL ? (const unsigned char*)"" : aad, aad_len, tag, 16,
                                   in == NULL ? (const unsigned char*)"" : in, out);
  }
  mbedtls_gcm_free(&gcm);
  return ret == 0 ? RET_OK : RET_FAIL;
}
#else
ret_t tk_crypto_random(uint8_t* out, uint32_t len) {
  (void)out;
  (void)len;
  return RET_NOT_IMPL;
}
ret_t tk_crypto_hmac_sha256(const uint8_t* key, uint32_t key_len, const uint8_t* data,
                            uint32_t data_len, uint8_t out[32]) {
  (void)key;
  (void)key_len;
  (void)data;
  (void)data_len;
  (void)out;
  return RET_NOT_IMPL;
}
ret_t tk_crypto_aes_gcm_encrypt(const uint8_t key[32], const uint8_t nonce[12], const uint8_t* aad,
                                uint32_t aad_len, const uint8_t* in, uint32_t in_len, uint8_t* out,
                                uint8_t tag[16]) {
  (void)key;
  (void)nonce;
  (void)aad;
  (void)aad_len;
  (void)in;
  (void)in_len;
  (void)out;
  (void)tag;
  return RET_NOT_IMPL;
}
ret_t tk_crypto_aes_gcm_decrypt(const uint8_t key[32], const uint8_t nonce[12], const uint8_t* aad,
                                uint32_t aad_len, const uint8_t* in, uint32_t in_len,
                                const uint8_t tag[16], uint8_t* out) {
  (void)key;
  (void)nonce;
  (void)aad;
  (void)aad_len;
  (void)in;
  (void)in_len;
  (void)tag;
  (void)out;
  return RET_NOT_IMPL;
}
#endif /*WITH_MBEDTLS*/
