#include "tkc/crypto.h"

#include <string.h>

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#endif

static uint32_t tk_sha1_rol32(uint32_t v, uint32_t bits) {
  return (v << bits) | (v >> (32u - bits));
}

static void tk_sha1_process_block(uint32_t h[5], const uint8_t block[64]) {
  uint32_t w[80];
  uint32_t a, b, c, d, e;
  int32_t i;
  for (i = 0; i < 16; i++) {
    w[i] = ((uint32_t)block[i * 4] << 24) | ((uint32_t)block[i * 4 + 1] << 16) |
           ((uint32_t)block[i * 4 + 2] << 8) | (uint32_t)block[i * 4 + 3];
  }
  for (i = 16; i < 80; i++) {
    w[i] = tk_sha1_rol32(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
  }
  a = h[0];
  b = h[1];
  c = h[2];
  d = h[3];
  e = h[4];
  for (i = 0; i < 80; i++) {
    uint32_t f, k, tmp;
    if (i < 20) {
      f = (b & c) | ((~b) & d);
      k = 0x5A827999u;
    } else if (i < 40) {
      f = b ^ c ^ d;
      k = 0x6ED9EBA1u;
    } else if (i < 60) {
      f = (b & c) | (b & d) | (c & d);
      k = 0x8F1BBCDCu;
    } else {
      f = b ^ c ^ d;
      k = 0xCA62C1D6u;
    }
    tmp = tk_sha1_rol32(a, 5) + f + e + k + w[i];
    e = d;
    d = c;
    c = tk_sha1_rol32(b, 30);
    b = a;
    a = tmp;
  }
  h[0] += a;
  h[1] += b;
  h[2] += c;
  h[3] += d;
  h[4] += e;
}

ret_t tk_crypto_sha1(const uint8_t* data, uint32_t data_len, uint8_t out[20]) {
  uint32_t h[5] = {0x67452301u, 0xEFCDAB89u, 0x98BADCFEu, 0x10325476u, 0xC3D2E1F0u};
  uint8_t tail[128];
  uint32_t off = 0;
  uint32_t rem;
  uint32_t pad_len;
  uint64_t bit_len = (uint64_t)data_len * 8u;
  int32_t i;
  if (out == NULL || (data == NULL && data_len > 0)) return RET_BAD_PARAMS;
  while (off + 64u <= data_len) {
    tk_sha1_process_block(h, data + off);
    off += 64u;
  }
  rem = data_len - off;
  memset(tail, 0, sizeof(tail));
  if (rem > 0) memcpy(tail, data + off, rem);
  tail[rem] = 0x80u;
  pad_len = (rem + 1u + 8u <= 64u) ? 64u : 128u;
  for (i = 0; i < 8; i++) {
    tail[pad_len - 8u + (uint32_t)i] = (uint8_t)((bit_len >> (56 - 8 * i)) & 0xFFu);
  }
  tk_sha1_process_block(h, tail);
  if (pad_len == 128u) tk_sha1_process_block(h, tail + 64);
  for (i = 0; i < 5; i++) {
    out[i * 4] = (uint8_t)((h[i] >> 24) & 0xFFu);
    out[i * 4 + 1] = (uint8_t)((h[i] >> 16) & 0xFFu);
    out[i * 4 + 2] = (uint8_t)((h[i] >> 8) & 0xFFu);
    out[i * 4 + 3] = (uint8_t)(h[i] & 0xFFu);
  }
  return RET_OK;
}

#ifdef WITH_MBEDTLS
#include "tkc/mem.h"
#include "tkc/utils.h"
#include "mbedtls/md.h"
#include "mbedtls/gcm.h"
#ifndef __EMSCRIPTEN__
#include "mbedtls/entropy.h"
#include "mbedtls/ctr_drbg.h"
#endif

ret_t tk_crypto_random(uint8_t* out, uint32_t len) {
  if (out == NULL || len == 0) return RET_BAD_PARAMS;
#ifdef __EMSCRIPTEN__
  {
    int ok = EM_ASM_INT(
        {
          try {
            var c = (typeof globalThis !== 'undefined' && globalThis.crypto) ||
                    (typeof self !== 'undefined' && self.crypto);
            if (!c || !c.getRandomValues) return 0;
            c.getRandomValues(HEAPU8.subarray($0, $0 + $1));
            return 1;
          } catch (e) {
            return 0;
          }
        },
        out, len);
    return ok ? RET_OK : RET_FAIL;
  }
#else
  {
    mbedtls_entropy_context entropy;
    mbedtls_ctr_drbg_context drbg;
    const char* pers = "piGui crypto";
    int ret;
    mbedtls_entropy_init(&entropy);
    mbedtls_ctr_drbg_init(&drbg);
    ret = mbedtls_ctr_drbg_seed(&drbg, mbedtls_entropy_func, &entropy,
                                (const unsigned char*)pers, strlen(pers));
    if (ret == 0) ret = mbedtls_ctr_drbg_random(&drbg, out, len);
    mbedtls_ctr_drbg_free(&drbg);
    mbedtls_entropy_free(&entropy);
    return ret == 0 ? RET_OK : RET_FAIL;
  }
#endif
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
