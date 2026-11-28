/*
 * SPDX-License-Identifier: AGPL-3.0-or-later WITH Classpath-exception-2.0
 * Copyright (c) 2026 Saif Mukhtar
 *
 * OpenAVX - Open Audio-Video eXchange
 * src/avx_crypto.c - End-to-End Encryption v2 (X25519 + XChaCha20-Poly1305)
 */

#define _GNU_SOURCE
#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include "avx_crypto.h"
#include "monocypher.h"

#if defined(AVX_OS_POSIX)
    #include <fcntl.h>
    #include <unistd.h>
#elif defined(AVX_OS_WINDOWS)
    #include <bcrypt.h>
#endif

static inline void store_le16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
}

static inline void store_le32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static inline void store_le64(uint8_t *p, uint64_t v) {
    for (int i = 0; i < 8; ++i) {
        p[i] = (uint8_t)((v >> (8 * i)) & 0xFFu);
    }
}

void avx_crypto_secure_wipe(void *buf, size_t len) {
    if (buf && len > 0) {
        crypto_wipe(buf, len);
    }
}

int avx_crypto_random_bytes(void *out, size_t len) {
    if (!out || len == 0) return -1;
#if defined(AVX_OS_POSIX)
    int fd = open("/dev/urandom", O_RDONLY);
    if (fd < 0) return -1;
    uint8_t *p = (uint8_t *)out;
    size_t got = 0;
    while (got < len) {
        ssize_t r = read(fd, p + got, len - got);
        if (r < 0) {
            if (errno == EINTR) continue;
            close(fd);
            return -1;
        }
        if (r == 0) {
            close(fd);
            return -1;
        }
        got += (size_t)r;
    }
    close(fd);
    return 0;
#elif defined(AVX_OS_WINDOWS)
    if (BCryptGenRandom(NULL, (PUCHAR)out, (ULONG)len, BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0) {
        return -1;
    }
    return 0;
#else
    return -1;
#endif
}

int avx_crypto_x25519_keypair(uint8_t sk[AVX_CRYPTO_KEY_SIZE], uint8_t pk[AVX_CRYPTO_PK_SIZE]) {
    if (!sk || !pk) return -1;
    if (avx_crypto_random_bytes(sk, AVX_CRYPTO_KEY_SIZE) != 0) return -1;
    crypto_x25519_public_key(pk, sk);
    return 0;
}

static bool is_all_zero_32(const uint8_t buf[32]) {
    uint8_t acc = 0;
    for (int i = 0; i < 32; ++i) acc |= buf[i];
    return acc == 0;
}

static bool ct_eq_32(const uint8_t a[32], const uint8_t b[32]) {
    return crypto_verify32(a, b) == 0;
}

oavx_status_t oavx_generate_psk(char *out_buf, size_t out_cap) {
    if (!out_buf || out_cap < 65) return OAVX_ERR_INVALID_ARG;
    uint8_t raw[32];
    if (avx_crypto_random_bytes(raw, sizeof(raw)) != 0) {
        return OAVX_ERR_GENERIC;
    }
    static const char hex[] = "0123456789abcdef";
    for (size_t i = 0; i < sizeof(raw); ++i) {
        out_buf[i * 2 + 0] = hex[(raw[i] >> 4) & 0xF];
        out_buf[i * 2 + 1] = hex[raw[i] & 0xF];
    }
    out_buf[64] = '\0';
    crypto_wipe(raw, sizeof(raw));
    return OAVX_SUCCESS;
}

int avx_crypto_derive_psk(uint8_t psk_out[AVX_CRYPTO_KEY_SIZE], const char *passphrase) {
    if (!psk_out || !passphrase || passphrase[0] == '\0') return -1;
    crypto_blake2b_ctx bctx;
    const char dom[] = "OAVX_E2EE_v2_PSK_BLAKE2b";
    crypto_blake2b_init(&bctx, AVX_CRYPTO_KEY_SIZE);
    crypto_blake2b_update(&bctx, (const uint8_t *)dom, sizeof(dom) - 1);
    crypto_blake2b_update(&bctx, (const uint8_t *)passphrase, strlen(passphrase));
    crypto_blake2b_final(&bctx, psk_out);
    crypto_wipe(&bctx, sizeof(bctx));
    return 0;
}

void avx_crypto_hello_auth_r(uint8_t auth_out[AVX_CRYPTO_KEY_SIZE],
                             const uint8_t psk[AVX_CRYPTO_KEY_SIZE],
                             const uint8_t pk_r[AVX_CRYPTO_PK_SIZE]) {
    crypto_blake2b_ctx bctx;
    const char dom[] = "OAVX_E2EE_v2_R_HELLO";
    crypto_blake2b_keyed_init(&bctx, AVX_CRYPTO_KEY_SIZE, psk, AVX_CRYPTO_KEY_SIZE);
    crypto_blake2b_update(&bctx, (const uint8_t *)dom, sizeof(dom) - 1);
    crypto_blake2b_update(&bctx, pk_r, AVX_CRYPTO_PK_SIZE);
    crypto_blake2b_final(&bctx, auth_out);
    crypto_wipe(&bctx, sizeof(bctx));
}

bool avx_crypto_hello_verify_r(const uint8_t auth[AVX_CRYPTO_KEY_SIZE],
                               bool has_psk,
                               const uint8_t psk[AVX_CRYPTO_KEY_SIZE],
                               const uint8_t pk_r[AVX_CRYPTO_PK_SIZE]) {
    if (!has_psk) {
        return is_all_zero_32(auth);
    }
    uint8_t expected[AVX_CRYPTO_KEY_SIZE];
    avx_crypto_hello_auth_r(expected, psk, pk_r);
    bool ok = ct_eq_32(auth, expected);
    crypto_wipe(expected, sizeof(expected));
    return ok;
}

void avx_crypto_hello_auth_s(uint8_t auth_out[AVX_CRYPTO_KEY_SIZE],
                             const uint8_t psk[AVX_CRYPTO_KEY_SIZE],
                             const uint8_t pk_s[AVX_CRYPTO_PK_SIZE],
                             const uint8_t pk_r[AVX_CRYPTO_PK_SIZE]) {
    crypto_blake2b_ctx bctx;
    const char dom[] = "OAVX_E2EE_v2_S_HELLO";
    crypto_blake2b_keyed_init(&bctx, AVX_CRYPTO_KEY_SIZE, psk, AVX_CRYPTO_KEY_SIZE);
    crypto_blake2b_update(&bctx, (const uint8_t *)dom, sizeof(dom) - 1);
    crypto_blake2b_update(&bctx, pk_s, AVX_CRYPTO_PK_SIZE);
    crypto_blake2b_update(&bctx, pk_r, AVX_CRYPTO_PK_SIZE);
    crypto_blake2b_final(&bctx, auth_out);
    crypto_wipe(&bctx, sizeof(bctx));
}

bool avx_crypto_hello_verify_s(const uint8_t auth[AVX_CRYPTO_KEY_SIZE],
                               bool has_psk,
                               const uint8_t psk[AVX_CRYPTO_KEY_SIZE],
                               const uint8_t pk_s[AVX_CRYPTO_PK_SIZE],
                               const uint8_t pk_r[AVX_CRYPTO_PK_SIZE]) {
    if (!has_psk) {
        return is_all_zero_32(auth);
    }
    uint8_t expected[AVX_CRYPTO_KEY_SIZE];
    avx_crypto_hello_auth_s(expected, psk, pk_s, pk_r);
    bool ok = ct_eq_32(auth, expected);
    crypto_wipe(expected, sizeof(expected));
    return ok;
}

int avx_crypto_tcp_derive(avx_crypto_tcp_ctx_t *ctx, bool is_sender,
                          const uint8_t sk[AVX_CRYPTO_KEY_SIZE],
                          const uint8_t pk_local[AVX_CRYPTO_PK_SIZE],
                          const uint8_t pk_remote[AVX_CRYPTO_PK_SIZE],
                          const uint8_t psk[AVX_CRYPTO_KEY_SIZE]) {
    if (!ctx || !sk || !pk_local || !pk_remote) return -1;
    memset(ctx, 0, sizeof(*ctx));

    uint8_t shared[AVX_CRYPTO_KEY_SIZE];
    crypto_x25519(shared, sk, pk_remote);
    if (is_all_zero_32(shared)) {
        crypto_wipe(shared, sizeof(shared));
        return -1;
    }

    const uint8_t *pk_s = is_sender ? pk_local : pk_remote;
    const uint8_t *pk_r = is_sender ? pk_remote : pk_local;
    uint8_t psk_flag = psk ? 1u : 0u;

    uint8_t key_s2r[AVX_CRYPTO_KEY_SIZE];
    uint8_t key_r2s[AVX_CRYPTO_KEY_SIZE];

    crypto_blake2b_ctx bctx;
    const char tag_s2r[] = "OAVX_E2EE_v2_TCP_S2R";
    crypto_blake2b_init(&bctx, AVX_CRYPTO_KEY_SIZE);
    crypto_blake2b_update(&bctx, (const uint8_t *)tag_s2r, sizeof(tag_s2r) - 1);
    crypto_blake2b_update(&bctx, shared, sizeof(shared));
    crypto_blake2b_update(&bctx, pk_s, AVX_CRYPTO_PK_SIZE);
    crypto_blake2b_update(&bctx, pk_r, AVX_CRYPTO_PK_SIZE);
    crypto_blake2b_update(&bctx, &psk_flag, 1);
    if (psk) crypto_blake2b_update(&bctx, psk, AVX_CRYPTO_KEY_SIZE);
    crypto_blake2b_final(&bctx, key_s2r);

    const char tag_r2s[] = "OAVX_E2EE_v2_TCP_R2S";
    crypto_blake2b_init(&bctx, AVX_CRYPTO_KEY_SIZE);
    crypto_blake2b_update(&bctx, (const uint8_t *)tag_r2s, sizeof(tag_r2s) - 1);
    crypto_blake2b_update(&bctx, shared, sizeof(shared));
    crypto_blake2b_update(&bctx, pk_s, AVX_CRYPTO_PK_SIZE);
    crypto_blake2b_update(&bctx, pk_r, AVX_CRYPTO_PK_SIZE);
    crypto_blake2b_update(&bctx, &psk_flag, 1);
    if (psk) crypto_blake2b_update(&bctx, psk, AVX_CRYPTO_KEY_SIZE);
    crypto_blake2b_final(&bctx, key_r2s);

    crypto_wipe(&bctx, sizeof(bctx));
    crypto_wipe(shared, sizeof(shared));

    if (is_sender) {
        memcpy(ctx->tx_key, key_s2r, AVX_CRYPTO_KEY_SIZE);
        memcpy(ctx->rx_key, key_r2s, AVX_CRYPTO_KEY_SIZE);
    } else {
        memcpy(ctx->tx_key, key_r2s, AVX_CRYPTO_KEY_SIZE);
        memcpy(ctx->rx_key, key_s2r, AVX_CRYPTO_KEY_SIZE);
    }
    crypto_wipe(key_s2r, sizeof(key_s2r));
    crypto_wipe(key_r2s, sizeof(key_r2s));

    ctx->is_sender = is_sender;
    ctx->tx_seq = 0;
    ctx->rx_seq = 0;
    ctx->enabled = true;
    return 0;
}

void avx_crypto_tcp_destroy(avx_crypto_tcp_ctx_t *ctx) {
    if (!ctx) return;
    if (ctx->rx_buf) {
        crypto_wipe(ctx->rx_buf, ctx->rx_cap);
        free(ctx->rx_buf);
    }
    crypto_wipe(ctx, sizeof(*ctx));
}

bool avx_crypto_tcp_has_buffered(const avx_crypto_tcp_ctx_t *ctx) {
    return ctx && ctx->enabled && ctx->rx_pos < ctx->rx_len;
}

static bool tcp_send_raw_all(avx_socket_t fd, const void *buf, size_t len) {
    const uint8_t *p = (const uint8_t *)buf;
    size_t sent = 0;
    while (sent < len) {
        size_t rem = len - sent;
#if defined(AVX_OS_WINDOWS)
        int chunk = (rem > 0x7FFFFFFFu) ? 0x7FFFFFFF : (int)rem;
        ssize_t n = send(fd, (const char *)(p + sent), chunk, MSG_NOSIGNAL);
#else
        ssize_t n = send(fd, (const char *)(p + sent), rem, MSG_NOSIGNAL);
#endif
        if (n < 0) {
            int err = avx_socket_errno();
            if (err == EINTR) continue;
            if (err == AVX_EWOULDBLOCK || err == EAGAIN || err == EWOULDBLOCK) {
                avx_pollfd_t pfd = {.fd = fd, .events = POLLOUT, .revents = 0};
                if (avx_poll(&pfd, 1, 2000) <= 0) return false;
                continue;
            }
            return false;
        }
        if (n == 0) return false;
        sent += (size_t)n;
    }
    return true;
}

static ssize_t tcp_recv_raw_all(avx_socket_t fd, void *buf, size_t len, int timeout_ms) {
    uint8_t *p = (uint8_t *)buf;
    size_t got = 0;
    int64_t deadline_ns = (timeout_ms >= 0) ? (avx_time_ns() + (int64_t)timeout_ms * 1000000LL) : 0;

    while (got < len) {
        if (timeout_ms >= 0) {
            int64_t rem_ns = deadline_ns - avx_time_ns();
            if (rem_ns <= 0) return -1;
            int wait_ms = (int)(rem_ns / 1000000LL);
            if (wait_ms < 1) wait_ms = 1;
            avx_pollfd_t pfd = {.fd = fd, .events = POLLIN, .revents = 0};
            int pr = avx_poll(&pfd, 1, wait_ms);
            if (pr <= 0 || (pfd.revents & (POLLERR | POLLHUP))) return -1;
        }
        size_t rem = len - got;
#if defined(AVX_OS_WINDOWS)
        int chunk = (rem > 0x7FFFFFFFu) ? 0x7FFFFFFF : (int)rem;
        ssize_t n = recv(fd, (char *)(p + got), chunk, 0);
#else
        ssize_t n = recv(fd, (char *)(p + got), rem, 0);
#endif
        if (n < 0) {
            int err = avx_socket_errno();
            if (err == EINTR) continue;
            if (err == AVX_EWOULDBLOCK || err == EAGAIN || err == EWOULDBLOCK) {
                avx_pollfd_t pfd = {.fd = fd, .events = POLLIN, .revents = 0};
                int wait_ms = (timeout_ms >= 0) ? 10 : 2000;
                if (avx_poll(&pfd, 1, wait_ms) <= 0) return -1;
                continue;
            }
            return -1;
        }
        if (n == 0) return (got == 0) ? 0 : -1;
        got += (size_t)n;
    }
    return (ssize_t)got;
}

static void build_tcp_nonce(uint8_t nonce[AVX_CRYPTO_NONCE_SIZE], uint64_t seq, bool sender_to_receiver) {
    memset(nonce, 0, AVX_CRYPTO_NONCE_SIZE);
    store_le64(nonce, seq);
    nonce[8] = sender_to_receiver ? 0x01u : 0x02u;
    memcpy(nonce + 16, "OAVX_TCP", 8);
}

bool avx_crypto_tcp_sendv(avx_crypto_tcp_ctx_t *ctx, avx_socket_t fd,
                          const void *p1, size_t l1,
                          const void *p2, size_t l2) {
    if (fd == AVX_INVALID_SOCKET) return false;
    size_t total = l1 + l2;
    if (total == 0) return true;

    if (!ctx || !ctx->enabled) {
        if (l1 > 0 && !tcp_send_raw_all(fd, p1, l1)) return false;
        if (l2 > 0 && !tcp_send_raw_all(fd, p2, l2)) return false;
        return true;
    }

    if (total > AVX_E2EE_TCP_MAX_REC) return false;

    size_t wire_len = sizeof(avx_crypto_tcp_hdr_t) + total + AVX_CRYPTO_MAC_SIZE;
    uint8_t stack_buf[4096];
    uint8_t *wire = (wire_len <= sizeof(stack_buf)) ? stack_buf : (uint8_t *)malloc(wire_len);
    if (!wire) return false;

    avx_crypto_tcp_hdr_t hdr;
    hdr.magic = AVX_E2EE_TCP_REC_MAGIC;
    hdr.plain_len = (uint32_t)total;
    memcpy(wire, &hdr, sizeof(hdr));

    uint8_t *plain_tmp = wire + sizeof(hdr);
    if (l1 > 0) memcpy(plain_tmp, p1, l1);
    if (l2 > 0) memcpy(plain_tmp + l1, p2, l2);

    uint8_t nonce[AVX_CRYPTO_NONCE_SIZE];
    build_tcp_nonce(nonce, ctx->tx_seq, ctx->is_sender);
    ctx->tx_seq++;

    uint8_t *mac = plain_tmp + total;
    crypto_aead_lock(plain_tmp, mac, ctx->tx_key, nonce,
                     (const uint8_t *)&hdr, sizeof(hdr),
                     plain_tmp, total);
    crypto_wipe(nonce, sizeof(nonce));

    bool ok = tcp_send_raw_all(fd, wire, wire_len);
    if (wire != stack_buf) {
        crypto_wipe(wire, wire_len);
        free(wire);
    } else {
        crypto_wipe(stack_buf, wire_len);
    }
    return ok;
}

ssize_t avx_crypto_tcp_recv_all(avx_crypto_tcp_ctx_t *ctx, avx_socket_t fd,
                                void *buf, size_t len, int timeout_ms) {
    if (fd == AVX_INVALID_SOCKET || (!buf && len > 0)) return -1;
    if (len == 0) return 0;

    if (!ctx || !ctx->enabled) {
        return tcp_recv_raw_all(fd, buf, len, timeout_ms);
    }

    uint8_t *dst = (uint8_t *)buf;
    size_t copied = 0;

    while (copied < len) {
        if (ctx->rx_pos < ctx->rx_len) {
            size_t avail = ctx->rx_len - ctx->rx_pos;
            size_t take = (len - copied < avail) ? (len - copied) : avail;
            memcpy(dst + copied, ctx->rx_buf + ctx->rx_pos, take);
            ctx->rx_pos += take;
            copied += take;
            continue;
        }

        avx_crypto_tcp_hdr_t hdr;
        ssize_t hr = tcp_recv_raw_all(fd, &hdr, sizeof(hdr), timeout_ms);
        if (hr != (ssize_t)sizeof(hdr)) {
            return (copied > 0) ? (ssize_t)copied : hr;
        }
        if (hdr.magic != AVX_E2EE_TCP_REC_MAGIC || hdr.plain_len == 0 || hdr.plain_len > AVX_E2EE_TCP_MAX_REC) {
            return -1;
        }

        size_t need = (size_t)hdr.plain_len + AVX_CRYPTO_MAC_SIZE;
        if (ctx->rx_cap < need) {
            uint8_t *nb = (uint8_t *)realloc(ctx->rx_buf, need);
            if (!nb) return -1;
            ctx->rx_buf = nb;
            ctx->rx_cap = need;
        }

        if (tcp_recv_raw_all(fd, ctx->rx_buf, need, timeout_ms) != (ssize_t)need) {
            return -1;
        }

        uint8_t nonce[AVX_CRYPTO_NONCE_SIZE];
        build_tcp_nonce(nonce, ctx->rx_seq, !ctx->is_sender);
        const uint8_t *mac = ctx->rx_buf + hdr.plain_len;
        int dec_ok = crypto_aead_unlock(ctx->rx_buf, mac, ctx->rx_key, nonce,
                                        (const uint8_t *)&hdr, sizeof(hdr),
                                        ctx->rx_buf, hdr.plain_len);
        crypto_wipe(nonce, sizeof(nonce));
        if (dec_ok != 0) {
            return -1;
        }

        ctx->rx_seq++;
        ctx->rx_len = hdr.plain_len;
        ctx->rx_pos = 0;
    }

    return (ssize_t)copied;
}

static void build_rudp_nonce(uint8_t nonce[AVX_CRYPTO_NONCE_SIZE],
                             const uint8_t salt[AVX_CRYPTO_SALT_SIZE],
                             uint32_t frame_seq, uint16_t frag_idx, uint16_t frag_count) {
    memcpy(nonce, salt, AVX_CRYPTO_SALT_SIZE);
    store_le32(nonce + 8, frame_seq);
    store_le16(nonce + 12, frag_idx);
    store_le16(nonce + 14, frag_count);
    memcpy(nonce + 16, "OAVXE2E2", 8);
}

int avx_crypto_rudp_init_random(avx_crypto_rudp_ctx_t *ctx) {
    if (!ctx) return -1;
    memset(ctx, 0, sizeof(*ctx));
    if (avx_crypto_random_bytes(ctx->key, sizeof(ctx->key)) != 0 ||
        avx_crypto_random_bytes(ctx->session_salt, sizeof(ctx->session_salt)) != 0) {
        crypto_wipe(ctx, sizeof(*ctx));
        return -1;
    }
    ctx->enabled = true;
    return 0;
}

int avx_crypto_rudp_set_key(avx_crypto_rudp_ctx_t *ctx,
                            const uint8_t key[AVX_CRYPTO_KEY_SIZE],
                            const uint8_t salt[AVX_CRYPTO_SALT_SIZE]) {
    if (!ctx) return -1;
    if (!key || !salt) {
        crypto_wipe(ctx, sizeof(*ctx));
        return 0;
    }
    memcpy(ctx->key, key, AVX_CRYPTO_KEY_SIZE);
    memcpy(ctx->session_salt, salt, AVX_CRYPTO_SALT_SIZE);
    ctx->enabled = true;
    return 0;
}

void avx_crypto_rudp_wipe(avx_crypto_rudp_ctx_t *ctx) {
    if (!ctx) return;
    crypto_wipe(ctx, sizeof(*ctx));
}

int avx_crypto_rudp_encrypt(const avx_crypto_rudp_ctx_t *ctx,
                            uint32_t frame_seq, uint16_t frag_idx, uint16_t frag_count,
                            const void *ad, size_t ad_len,
                            const void *plain, size_t plain_len,
                            void *out_buf, size_t *out_len) {
    if (!ctx || !ctx->enabled || !out_buf || !out_len) return -1;
    if (plain_len > 0 && !plain) return -1;

    size_t required = plain_len + AVX_CRYPTO_RUDP_OVERHEAD;
    if (*out_len < required) {
        *out_len = required;
        return -1;
    }

    uint8_t nonce[AVX_CRYPTO_NONCE_SIZE];
    build_rudp_nonce(nonce, ctx->session_salt, frame_seq, frag_idx, frag_count);

    uint8_t *cipher = (uint8_t *)out_buf;
    uint8_t *mac = cipher + plain_len;
    crypto_aead_lock(cipher, mac, ctx->key, nonce,
                     (const uint8_t *)ad, ad_len,
                     (const uint8_t *)plain, plain_len);
    crypto_wipe(nonce, sizeof(nonce));
    *out_len = required;
    return 0;
}

int avx_crypto_rudp_decrypt(const avx_crypto_rudp_ctx_t *ctx,
                            uint32_t frame_seq, uint16_t frag_idx, uint16_t frag_count,
                            const void *ad, size_t ad_len,
                            const void *in_buf, size_t in_len,
                            void *plain_out, size_t *out_plain_len) {
    if (!ctx || !ctx->enabled || !in_buf || !plain_out || !out_plain_len) return -1;
    if (in_len < AVX_CRYPTO_RUDP_OVERHEAD) return -1;

    size_t cipher_len = in_len - AVX_CRYPTO_RUDP_OVERHEAD;
    const uint8_t *cipher = (const uint8_t *)in_buf;
    const uint8_t *mac = cipher + cipher_len;

    uint8_t nonce[AVX_CRYPTO_NONCE_SIZE];
    build_rudp_nonce(nonce, ctx->session_salt, frame_seq, frag_idx, frag_count);

    int ret = crypto_aead_unlock((uint8_t *)plain_out, mac, ctx->key, nonce,
                                 (const uint8_t *)ad, ad_len,
                                 cipher, cipher_len);
    crypto_wipe(nonce, sizeof(nonce));
    if (ret != 0) return -1;

    *out_plain_len = cipher_len;
    return 0;
}
