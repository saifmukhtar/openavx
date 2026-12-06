/*
 * SPDX-License-Identifier: AGPL-3.0-or-later WITH Classpath-exception-2.0
 * Copyright (c) 2026 Saif Mukhtar
 *
 * OpenAVX - Open Audio-Video eXchange
 * test/openavx_crypto_test.c - E2EE v2 (X25519 + XChaCha20-Poly1305) Verification
 */

#define _GNU_SOURCE
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "avx_crypto.h"
#include "avx_platform.h"
#include "avx_udp.h"
#include "openavx.h"

#if defined(AVX_OS_POSIX)
#include <arpa/inet.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

static uint16_t get_bound_port(avx_socket_t sock) {
    struct sockaddr_storage ss;
    avx_socklen_t len = sizeof(ss);
    if (getsockname(sock, (struct sockaddr *)&ss, &len) != 0) return 0;
    if (ss.ss_family == AF_INET) return ntohs(((struct sockaddr_in *)&ss)->sin_port);
    if (ss.ss_family == AF_INET6) return ntohs(((struct sockaddr_in6 *)&ss)->sin6_port);
    return 0;
}

static void make_loopback(struct sockaddr_in *sa, uint16_t port) {
    memset(sa, 0, sizeof(*sa));
    sa->sin_family = AF_INET;
    sa->sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    sa->sin_port = htons(port);
}

static void test_x25519_and_tcp_records(void) {
    printf("[*] Test 1: X25519 Key Derivation, Low-Order Reject & TCP Records...\n");
    uint8_t sk_s[AVX_CRYPTO_KEY_SIZE], pk_s[AVX_CRYPTO_PK_SIZE];
    uint8_t sk_r[AVX_CRYPTO_KEY_SIZE], pk_r[AVX_CRYPTO_PK_SIZE];
    assert(avx_crypto_x25519_keypair(sk_s, pk_s) == 0);
    assert(avx_crypto_x25519_keypair(sk_r, pk_r) == 0);

    uint8_t zero_pk[AVX_CRYPTO_PK_SIZE] = {0};
    avx_crypto_tcp_ctx_t bad_ctx;
    assert(avx_crypto_tcp_derive(&bad_ctx, true, sk_s, pk_s, zero_pk, NULL) != 0);

    avx_crypto_tcp_ctx_t s_ctx, r_ctx;
    assert(avx_crypto_tcp_derive(&s_ctx, true, sk_s, pk_s, pk_r, NULL) == 0);
    assert(avx_crypto_tcp_derive(&r_ctx, false, sk_r, pk_r, pk_s, NULL) == 0);
    avx_crypto_secure_wipe(sk_s, sizeof(sk_s));
    avx_crypto_secure_wipe(sk_r, sizeof(sk_r));

#if defined(AVX_OS_POSIX)
    int sv[2];
    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0);
    const char *msg = "OpenAVX_E2EE_v2_TCP_Record";
    assert(avx_crypto_tcp_sendv(&s_ctx, (avx_socket_t)sv[0], msg, strlen(msg), NULL, 0));
    char rbuf[64] = {0};
    assert(avx_crypto_tcp_recv_all(&r_ctx, (avx_socket_t)sv[1], rbuf, strlen(msg), 500) == (ssize_t)strlen(msg));
    assert(memcmp(rbuf, msg, strlen(msg)) == 0);

    /* Tamper 1 bit in MAC -> must fail */
    assert(avx_crypto_tcp_sendv(&s_ctx, (avx_socket_t)sv[0], msg, strlen(msg), NULL, 0));
    uint8_t wire[128];
    ssize_t wlen = recv(sv[1], wire, sizeof(wire), 0);
    assert(wlen > (ssize_t)sizeof(avx_crypto_tcp_hdr_t));
    wire[wlen - 1] ^= 0x01;
    assert(send(sv[0], wire, (size_t)wlen, 0) == wlen);
    assert(avx_crypto_tcp_recv_all(&r_ctx, (avx_socket_t)sv[1], rbuf, strlen(msg), 200) < 0);
    close(sv[0]);
    close(sv[1]);
#endif

    avx_crypto_tcp_destroy(&s_ctx);
    avx_crypto_tcp_destroy(&r_ctx);
    printf("    [PASS] Test 1 passed.\n");
}

static void test_rudp_aead_and_bitmap_resilience(void) {
    printf("[*] Test 2: RUDP AEAD, Forged-Bitmap Resilience & Session Isolation...\n");
    avx_socket_t tx_sock = avx_udp_create_socket_bind("127.0.0.1", 0, true);
    avx_socket_t rx_sock = avx_udp_create_socket_bind("127.0.0.1", 0, true);
    avx_socket_t atk_sock = avx_udp_create_socket_bind("127.0.0.1", 0, true);
    assert(tx_sock != AVX_INVALID_SOCKET && rx_sock != AVX_INVALID_SOCKET && atk_sock != AVX_INVALID_SOCKET);

    struct sockaddr_in tx_sa, rx_sa;
    make_loopback(&tx_sa, get_bound_port(tx_sock));
    make_loopback(&rx_sa, get_bound_port(rx_sock));

    avx_crypto_rudp_ctx_t kctx;
    assert(avx_crypto_rudp_init_random(&kctx) == 0);

    avx_udp_rudp_sender_t *tx = avx_udp_rudp_sender_create(tx_sock, 8);
    avx_udp_rudp_receiver_t *rx = avx_udp_rudp_receiver_create(rx_sock);
    assert(avx_udp_rudp_sender_set_key(tx, kctx.key, kctx.session_salt) == 0);
    assert(avx_udp_rudp_receiver_set_key(rx, kctx.key, kctx.session_salt) == 0);

    /* Send forged fragment with garbage MAC before real frame */
    uint8_t forged[sizeof(avx_udp_header_t) + AVX_UDP_MAX_FRAG_SIZE + AVX_CRYPTO_RUDP_OVERHEAD];
    memset(forged, 0xAA, sizeof(forged));
    avx_udp_header_t *fh = (avx_udp_header_t *)forged;
    memset(fh, 0, sizeof(*fh));
    fh->magic = OAVX_UDP_MAGIC;
    fh->frame_seq = 10;
    fh->frag_idx = 1;
    fh->frag_count = 4;
    fh->fourcc = OAVX_FOURCC_VIDEO_TYPE_BGRA;
    fh->payload_len = AVX_UDP_MAX_FRAG_SIZE;
    fh->reserved = AVX_UDP_FLAG_ENCRYPTED;
    sendto(atk_sock, (const char *)forged, sizeof(forged), 0, (struct sockaddr *)&rx_sa, sizeof(rx_sa));
    avx_sleep_ms(5);

    uint8_t payload[5000], out[8192];
    for (size_t i = 0; i < sizeof(payload); ++i)
        payload[i] = (uint8_t)((i * 31 + 7) & 0xFF);
    assert(avx_udp_rudp_send_frame(tx, &rx_sa, 10, OAVX_FOURCC_VIDEO_TYPE_BGRA, 1000, payload, sizeof(payload)) == 0);

    size_t out_len = 0;
    uint32_t out_fcc = 0;
    int64_t out_tc = 0;
    assert(avx_udp_rudp_recv_frame(rx, &tx_sa, out, sizeof(out), &out_len, &out_fcc, &out_tc, 200) == 0);
    assert(out_len == sizeof(payload));
    assert(memcmp(out, payload, sizeof(payload)) == 0);

    /* Cross-session key isolation: rotate receiver to a new random key -> old key rejected */
    avx_crypto_rudp_ctx_t kctx2;
    assert(avx_crypto_rudp_init_random(&kctx2) == 0);
    assert(avx_udp_rudp_receiver_set_key(rx, kctx2.key, kctx2.session_salt) == 0);
    assert(avx_udp_rudp_send_frame(tx, &rx_sa, 11, OAVX_FOURCC_VIDEO_TYPE_BGRA, 1100, payload, sizeof(payload)) == 0);
    assert(avx_udp_rudp_recv_frame(rx, &tx_sa, out, sizeof(out), &out_len, &out_fcc, &out_tc, 60) != 0);

    avx_crypto_rudp_wipe(&kctx);
    avx_crypto_rudp_wipe(&kctx2);
    avx_udp_rudp_sender_destroy(tx);
    avx_udp_rudp_receiver_destroy(rx);
    avx_socket_close(atk_sock);
    avx_socket_close(tx_sock);
    avx_socket_close(rx_sock);
    printf("    [PASS] Test 2 passed.\n");
}

static void test_e2e_stream_tcp_and_rudp(void) {
    printf("[*] Test 3: End-to-End Zero-Config E2EE v2 (TCP, RUDP & UDP)...\n");
    oavx_context_t *ctx = oavx_context_create();
    assert(ctx != NULL);

    oavx_transport_e transports[3] = {OAVX_TRANSPORT_TCP, OAVX_TRANSPORT_RUDP, OAVX_TRANSPORT_UDP};
    for (int t = 0; t < 3; ++t) {
        oavx_stream_config_t sc = {.name = (t == 0) ? "E2EE_TCP" : (t == 1 ? "E2EE_RUDP" : "E2EE_UDP"),
                                   .direction = OAVX_DIR_TRANSMIT,
                                   .clock_sync = false,
                                   .transport = transports[t]};
        oavx_stream_t *tx = oavx_stream_open(ctx, &sc);
        assert(tx != NULL);
        const oavx_endpoint_t *ep = oavx_stream_get_endpoint(tx);

        oavx_stream_config_t rc = {.name = "E2EE_RX",
                                   .endpoint = ep->address,
                                   .direction = OAVX_DIR_RECEIVE,
                                   .color_format = OAVX_COLOR_FORMAT_BGRX_BGRA,
                                   .bandwidth = OAVX_BANDWIDTH_HIGHEST,
                                   .clock_sync = false,
                                   .transport = transports[t]};
        oavx_stream_t *rx = oavx_stream_open(ctx, &rc);
        assert(rx != NULL);
        assert(oavx_stream_get_connection_count(tx, 1000) >= 1);

        uint8_t fb[320 * 180 * 4];
        memset(fb, 0x5A, sizeof(fb));
        oavx_video_frame_t vf = {.width = 320,
                                 .height = 180,
                                 .fourcc = OAVX_FOURCC_VIDEO_TYPE_BGRA,
                                 .scan_type = OAVX_SCAN_PROGRESSIVE,
                                 .planes = {fb},
                                 .strides = {320 * 4},
                                 .framerate = {30, 1}};

        bool got = false;
        for (int i = 0; i < 10 && !got; ++i) {
            vf.pts_ns = (uint64_t)(i + 1) * 33333333ULL;
            oavx_stream_send_video(tx, &vf);
            oavx_video_frame_t out = {0};
            if (oavx_stream_receive(rx, &out, NULL, NULL, 100) == OAVX_FRAME_TYPE_VIDEO) {
                got = true;
                oavx_stream_release_video(rx, &out);
            }
        }
        assert(got);
        oavx_stream_close(rx);
        oavx_stream_close(tx);
    }
    oavx_context_destroy(ctx);
    printf("    [PASS] Test 3 passed.\n");
}

static void test_psk_auth_and_keygen(void) {
    printf("[*] Test 4: oavx_generate_psk() & Mutual PSK Auth (TCP & RUDP)...\n");
    char psk1[65] = {0}, psk2[65] = {0};
    assert(oavx_generate_psk(psk1, 64) == OAVX_ERR_INVALID_ARG);
    assert(oavx_generate_psk(psk1, sizeof(psk1)) == OAVX_SUCCESS);
    assert(oavx_generate_psk(psk2, sizeof(psk2)) == OAVX_SUCCESS);
    assert(strlen(psk1) == 64 && strlen(psk2) == 64);
    assert(strcmp(psk1, psk2) != 0);

    oavx_context_t *ctx = oavx_context_create();
    assert(ctx != NULL);

    uint8_t fb[320 * 180 * 4];
    memset(fb, 0x3C, sizeof(fb));
    oavx_video_frame_t vf = {.width = 320,
                             .height = 180,
                             .fourcc = OAVX_FOURCC_VIDEO_TYPE_BGRA,
                             .scan_type = OAVX_SCAN_PROGRESSIVE,
                             .planes = {fb},
                             .strides = {320 * 4},
                             .framerate = {30, 1}};

    oavx_transport_e transports[3] = {OAVX_TRANSPORT_TCP, OAVX_TRANSPORT_RUDP, OAVX_TRANSPORT_UDP};
    for (int t = 0; t < 3; ++t) {
        oavx_stream_config_t sc = {
            .name = (t == 0) ? "PSK_TCP" : (t == 1 ? "PSK_RUDP" : "PSK_UDP"),
            .direction = OAVX_DIR_TRANSMIT,
            .clock_sync = false,
            .transport = transports[t],
            .passphrase = psk1 /* ggignore */
        };
        oavx_stream_t *tx = oavx_stream_open(ctx, &sc);
        assert(tx != NULL);
        const oavx_endpoint_t *ep = oavx_stream_get_endpoint(tx);

        /* Wrong PSK and NULL PSK must both be rejected */
        oavx_stream_config_t rc_wrong = {
            .name = "PSK_RX_WRONG",
            .endpoint = ep->address,
            .direction = OAVX_DIR_RECEIVE,
            .color_format = OAVX_COLOR_FORMAT_BGRX_BGRA,
            .bandwidth = OAVX_BANDWIDTH_HIGHEST,
            .clock_sync = false,
            .transport = transports[t],
            .passphrase = psk2 /* ggignore */
        };
        oavx_stream_t *rx_wrong = oavx_stream_open(ctx, &rc_wrong);

        oavx_stream_config_t rc_none = rc_wrong;
        rc_none.name = "PSK_RX_NONE";
        rc_none.passphrase = NULL;
        oavx_stream_t *rx_none = oavx_stream_open(ctx, &rc_none);

        oavx_stream_config_t rc_good = rc_wrong;
        rc_good.name = "PSK_RX_GOOD";
        rc_good.passphrase = psk1; /* ggignore */
        oavx_stream_t *rx_good = oavx_stream_open(ctx, &rc_good);

        assert(oavx_stream_get_connection_count(tx, 1000) >= 1);

        bool got_good = false, got_wrong = false, got_none = false;
        for (int i = 0; i < 10 && !got_good; ++i) {
            vf.pts_ns = (uint64_t)(i + 1) * 33333333ULL;
            oavx_stream_send_video(tx, &vf);
            oavx_video_frame_t out = {0};
            if (!got_good && oavx_stream_receive(rx_good, &out, NULL, NULL, 100) == OAVX_FRAME_TYPE_VIDEO) {
                got_good = true;
                oavx_stream_release_video(rx_good, &out);
            }
            if (!got_wrong && oavx_stream_receive(rx_wrong, &out, NULL, NULL, 20) == OAVX_FRAME_TYPE_VIDEO) {
                got_wrong = true;
                oavx_stream_release_video(rx_wrong, &out);
            }
            if (!got_none && oavx_stream_receive(rx_none, &out, NULL, NULL, 20) == OAVX_FRAME_TYPE_VIDEO) {
                got_none = true;
                oavx_stream_release_video(rx_none, &out);
            }
        }
        assert(got_good);
        assert(!got_wrong);
        assert(!got_none);

        oavx_stream_close(rx_good);
        oavx_stream_close(rx_wrong);
        oavx_stream_close(rx_none);
        oavx_stream_close(tx);
    }

    oavx_context_destroy(ctx);
    printf("    [PASS] Test 4 passed.\n");
}

int main(void) {
    oavx_context_t *net_init = oavx_context_create();
    assert(net_init != NULL);
    test_x25519_and_tcp_records();
    test_rudp_aead_and_bitmap_resilience();
    test_e2e_stream_tcp_and_rudp();
    test_psk_auth_and_keygen();
    oavx_context_destroy(net_init);
    printf("[*] All E2EE v2 tests passed.\n");
    return 0;
}
