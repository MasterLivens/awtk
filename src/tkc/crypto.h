/**
 * \file crypto.h
 * \brief 轻量密码学接口（AES-256-GCM / HMAC-SHA256 / 随机数），供远程会话加密通道使用。
 */
#ifndef TK_CRYPTO_H
#define TK_CRYPTO_H

#include "tkc/types_def.h"

BEGIN_C_DECLS

/** 用系统熵源填充随机字节。 */
ret_t tk_crypto_random(uint8_t* out, uint32_t len);
/** SHA-1 摘要；输出 20 字节（WebSocket 握手等协议使用）。 */
ret_t tk_crypto_sha1(const uint8_t* data, uint32_t data_len, uint8_t out[20]);
/** HMAC-SHA256；输出 32 字节。 */
ret_t tk_crypto_hmac_sha256(const uint8_t* key, uint32_t key_len, const uint8_t* data,
                            uint32_t data_len, uint8_t out[32]);
/** AES-256-GCM 加密；out 至少 in_len 字节，tag 输出 16 字节。 */
ret_t tk_crypto_aes_gcm_encrypt(const uint8_t key[32], const uint8_t nonce[12], const uint8_t* aad,
                                uint32_t aad_len, const uint8_t* in, uint32_t in_len, uint8_t* out,
                                uint8_t tag[16]);
/** AES-256-GCM 解密并校验 tag；out 至少 in_len 字节。 */
ret_t tk_crypto_aes_gcm_decrypt(const uint8_t key[32], const uint8_t nonce[12], const uint8_t* aad,
                                uint32_t aad_len, const uint8_t* in, uint32_t in_len,
                                const uint8_t tag[16], uint8_t* out);

END_C_DECLS

#endif /*TK_CRYPTO_H*/
