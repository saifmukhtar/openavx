/*
 * SPDX-License-Identifier: AGPL-3.0-or-later WITH Classpath-exception-2.0
 * Copyright (c) 2026 Saif Mukhtar
 *
 * OpenAVX - Open Audio-Video eXchange
 * include/avx_crypto.h - End-to-End Encryption v2 (X25519 + XChaCha20-Poly1305)
 */

#ifndef AVX_CRYPTO_H
#define AVX_CRYPTO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "avx_platform.h"
#include "openavx.h"

#define AVX_CRYPTO_KEY_SIZE      32
#define AVX_CRYPTO_MAC_SIZE      16
#define AVX_CRYPTO_NONCE_SIZE    24
#define AVX_CRYPTO_SALT_SIZE     8
#define AVX_CRYPTO_PK_SIZE       32
#define AVX_CRYPTO_RUDP_OVERHEAD AVX_CRYPTO_MAC_SIZE

#define AVX_E2EE_HELLO_MAGIC     0x32455641u /* 'AVE2' */
#define AVX_E2EE_TCP_REC_MAGIC   0x52453245u /* 'E2ER' */
#define AVX_E2EE_TCP_MAX_REC     (256u * 1024u * 1024u + 4096u)

#ifdef __cplusplus
extern "C" {
#endif

AVX_PACKED_START
typedef struct {
    uint32_t magic;
    uint8_t  pk[AVX_CRYPTO_PK_SIZE];
    uint8_t  auth[AVX_CRYPTO_KEY_SIZE];
} AVX_PACKED avx_crypto_hello_t;

typedef struct {
    uint32_t magic;
    uint32_t plain_len;
} AVX_PACKED avx_crypto_tcp_hdr_t;
AVX_PACKED_END

typedef struct {
    uint8_t key[AVX_CRYPTO_KEY_SIZE];
    uint8_t session_salt[AVX_CRYPTO_SALT_SIZE];
    bool    enabled;
} avx_crypto_rudp_ctx_t;

typedef struct {
    uint8_t  tx_key[AVX_CRYPTO_KEY_SIZE];
    uint8_t  rx_key[AVX_CRYPTO_KEY_SIZE];
    uint64_t tx_seq;
    uint64_t rx_seq;
    bool     is_sender;
    bool     enabled;
    uint8_t *rx_buf;
    size_t   rx_cap;
    size_t   rx_len;
    size_t   rx_pos;
} avx_crypto_tcp_ctx_t;

OPENAVX_API void avx_crypto_secure_wipe(void *buf, size_t len);
OPENAVX_API int  avx_crypto_random_bytes(void *out, size_t len);
OPENAVX_API int  avx_crypto_x25519_keypair(uint8_t sk[AVX_CRYPTO_KEY_SIZE], uint8_t pk[AVX_CRYPTO_PK_SIZE]);
OPENAVX_API int  avx_crypto_derive_psk(uint8_t psk_out[AVX_CRYPTO_KEY_SIZE], const char *passphrase);
OPENAVX_API void avx_crypto_hello_auth_r(uint8_t auth_out[AVX_CRYPTO_KEY_SIZE],
                                         const uint8_t psk[AVX_CRYPTO_KEY_SIZE],
                                         const uint8_t pk_r[AVX_CRYPTO_PK_SIZE]);
OPENAVX_API bool avx_crypto_hello_verify_r(const uint8_t auth[AVX_CRYPTO_KEY_SIZE],
                                           bool has_psk,
                                           const uint8_t psk[AVX_CRYPTO_KEY_SIZE],
                                           const uint8_t pk_r[AVX_CRYPTO_PK_SIZE]);
OPENAVX_API void avx_crypto_hello_auth_s(uint8_t auth_out[AVX_CRYPTO_KEY_SIZE],
                                         const uint8_t psk[AVX_CRYPTO_KEY_SIZE],
                                         const uint8_t pk_s[AVX_CRYPTO_PK_SIZE],
                                         const uint8_t pk_r[AVX_CRYPTO_PK_SIZE]);
OPENAVX_API bool avx_crypto_hello_verify_s(const uint8_t auth[AVX_CRYPTO_KEY_SIZE],
                                           bool has_psk,
                                           const uint8_t psk[AVX_CRYPTO_KEY_SIZE],
                                           const uint8_t pk_s[AVX_CRYPTO_PK_SIZE],
                                           const uint8_t pk_r[AVX_CRYPTO_PK_SIZE]);

OPENAVX_API int  avx_crypto_tcp_derive(avx_crypto_tcp_ctx_t *ctx, bool is_sender,
                                       const uint8_t sk[AVX_CRYPTO_KEY_SIZE],
                                       const uint8_t pk_local[AVX_CRYPTO_PK_SIZE],
                                       const uint8_t pk_remote[AVX_CRYPTO_PK_SIZE],
                                       const uint8_t psk[AVX_CRYPTO_KEY_SIZE]);
OPENAVX_API void avx_crypto_tcp_destroy(avx_crypto_tcp_ctx_t *ctx);
OPENAVX_API bool avx_crypto_tcp_has_buffered(const avx_crypto_tcp_ctx_t *ctx);
OPENAVX_API bool avx_crypto_tcp_sendv(avx_crypto_tcp_ctx_t *ctx, avx_socket_t fd,
                                      const void *p1, size_t l1,
                                      const void *p2, size_t l2);
OPENAVX_API ssize_t avx_crypto_tcp_recv_all(avx_crypto_tcp_ctx_t *ctx, avx_socket_t fd,
                                            void *buf, size_t len, int timeout_ms);

OPENAVX_API int  avx_crypto_rudp_init_random(avx_crypto_rudp_ctx_t *ctx);
OPENAVX_API int  avx_crypto_rudp_set_key(avx_crypto_rudp_ctx_t *ctx,
                                         const uint8_t key[AVX_CRYPTO_KEY_SIZE],
                                         const uint8_t salt[AVX_CRYPTO_SALT_SIZE]);
OPENAVX_API void avx_crypto_rudp_wipe(avx_crypto_rudp_ctx_t *ctx);
OPENAVX_API int  avx_crypto_rudp_encrypt(const avx_crypto_rudp_ctx_t *ctx,
                                         uint32_t frame_seq, uint16_t frag_idx, uint16_t frag_count,
                                         const void *ad, size_t ad_len,
                                         const void *plain, size_t plain_len,
                                         void *out_buf, size_t *out_len);
OPENAVX_API int  avx_crypto_rudp_decrypt(const avx_crypto_rudp_ctx_t *ctx,
                                         uint32_t frame_seq, uint16_t frag_idx, uint16_t frag_count,
                                         const void *ad, size_t ad_len,
                                         const void *in_buf, size_t in_len,
                                         void *plain_out, size_t *out_plain_len);

#ifdef __cplusplus
}
#endif

#endif /* AVX_CRYPTO_H */
