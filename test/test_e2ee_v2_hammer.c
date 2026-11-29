/*
 * SPDX-License-Identifier: AGPL-3.0-or-later WITH Classpath-exception-2.0
 * Copyright (c) 2026 Saif Mukhtar
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>

#include "openavx.h"
#include "avx_platform.h"
#include "avx_crypto.h"
#include "avx_udp.h"

static void make_loopback_addr(struct sockaddr_in *sa, uint16_t port) {
    memset(sa, 0, sizeof(*sa));
    sa->sin_family = AF_INET;
    sa->sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    sa->sin_port = htons(port);
}

static uint16_t get_bound_port(avx_socket_t sock) {
    struct sockaddr_storage ss;
    avx_socklen_t len = sizeof(ss);
    if (getsockname(sock, (struct sockaddr *)&ss, &len) != 0) return 0;
    if (ss.ss_family == AF_INET) return ntohs(((struct sockaddr_in *)&ss)->sin_port);
    if (ss.ss_family == AF_INET6) return ntohs(((struct sockaddr_in6 *)&ss)->sin6_port);
    return 0;
}

static void make_tcp_pair(avx_socket_t sv[2]) {
    avx_socket_t lfd = socket(AF_INET, SOCK_STREAM, 0);
    if (lfd == AVX_INVALID_SOCKET) exit(1);
    int opt = 1;
    setsockopt(lfd, SOL_SOCKET, SO_REUSEADDR, (const char *)&opt, sizeof(opt));
    struct sockaddr_in sa;
    make_loopback_addr(&sa, 0);
    if (bind(lfd, (struct sockaddr *)&sa, sizeof(sa)) != 0 || listen(lfd, 1) != 0) exit(1);
    uint16_t port = get_bound_port(lfd);

    avx_socket_t cfd = socket(AF_INET, SOCK_STREAM, 0);
    if (cfd == AVX_INVALID_SOCKET) exit(1);
    make_loopback_addr(&sa, port);
    if (connect(cfd, (struct sockaddr *)&sa, sizeof(sa)) != 0) exit(1);
    avx_socket_t afd = accept(lfd, NULL, NULL);
    if (afd == AVX_INVALID_SOCKET) exit(1);
    avx_socket_close(lfd);
    sv[0] = cfd;
    sv[1] = afd;
}

static void fill_pattern(uint8_t *buf, size_t len, uint8_t seed) {
    for (size_t i = 0; i < len; ++i) {
        buf[i] = (uint8_t)((i * 37 + seed) & 0xFF);
    }
}

/* 1. X25519 low-order reject + TCP record replay, tamper, bogus len, auth bit-flip */
static void test_tcp_and_auth_corners(void) {
    printf("=== 1. X25519, Auth Tag & TCP Record Corner Cases ===\n");
    uint8_t sk_s[32], pk_s[32], sk_r[32], pk_r[32], psk[32];
    if (avx_crypto_x25519_keypair(sk_s, pk_s) != 0 || avx_crypto_x25519_keypair(sk_r, pk_r) != 0) exit(1);
    avx_crypto_derive_psk(psk, "CornerTestKey2026");

    uint8_t zero_pk[32] = {0};
    avx_crypto_tcp_ctx_t bad_ctx;
    int zr = avx_crypto_tcp_derive(&bad_ctx, true, sk_s, pk_s, zero_pk, psk);
    printf("  All-zero peer pk rejected        | ret=%d -> %s\n", zr, (zr != 0) ? "OK" : "FAIL");

    /* Auth tag 1-bit flip rejection */
    uint8_t auth_r[32], auth_s[32];
    avx_crypto_hello_auth_r(auth_r, psk, pk_r);
    bool vr_ok = avx_crypto_hello_verify_r(auth_r, true, psk, pk_r);
    auth_r[15] ^= 0x01;
    bool vr_flip = avx_crypto_hello_verify_r(auth_r, true, psk, pk_r);
    avx_crypto_hello_auth_s(auth_s, psk, pk_s, pk_r);
    bool vs_ok = avx_crypto_hello_verify_s(auth_s, true, psk, pk_s, pk_r);
    auth_s[0] ^= 0x80;
    bool vs_flip = avx_crypto_hello_verify_s(auth_s, true, psk, pk_s, pk_r);
    printf("  Hello auth_r / auth_s bit-flip   | r=%d/%d s=%d/%d -> %s\n", vr_ok, vr_flip, vs_ok, vs_flip,
           (vr_ok && !vr_flip && vs_ok && !vs_flip) ? "OK" : "FAIL");

    avx_crypto_tcp_ctx_t s_ctx, r_ctx;
    avx_crypto_tcp_derive(&s_ctx, true, sk_s, pk_s, pk_r, psk);
    avx_crypto_tcp_derive(&r_ctx, false, sk_r, pk_r, pk_s, psk);
    avx_crypto_secure_wipe(sk_s, sizeof(sk_s));
    avx_crypto_secure_wipe(sk_r, sizeof(sk_r));

    avx_socket_t sv[2];
    make_tcp_pair(sv);
    const char *msg = "CORNER_MSG_1";
    avx_crypto_tcp_sendv(&s_ctx, sv[0], msg, strlen(msg), NULL, 0);
    uint8_t wire[128];
    int wlen = (int)recv(sv[1], (char *)wire, sizeof(wire), 0);

    /* Send captured wire record once -> OK; replay exact same bytes -> REJECTED */
    send(sv[0], (const char *)wire, wlen, 0);
    char rbuf[64] = {0};
    int rr1 = avx_crypto_tcp_recv_all(&r_ctx, sv[1], rbuf, strlen(msg), 200);
    send(sv[0], (const char *)wire, wlen, 0);
    int rr_replay = avx_crypto_tcp_recv_all(&r_ctx, sv[1], rbuf, strlen(msg), 200);
    printf("  TCP E2ER replay rejected         | first=%d replay=%d -> %s\n", rr1, rr_replay,
           (rr1 == (int)strlen(msg) && rr_replay < 0) ? "OK" : "FAIL");

    /* Bogus plain_len = 0 and plain_len > MAX_REC */
    avx_crypto_tcp_hdr_t bad_hdr = {.magic = AVX_E2EE_TCP_REC_MAGIC, .plain_len = 0};
    send(sv[0], (const char *)&bad_hdr, sizeof(bad_hdr), 0);
    int rr_zero = avx_crypto_tcp_recv_all(&r_ctx, sv[1], rbuf, 4, 100);
    bad_hdr.plain_len = AVX_E2EE_TCP_MAX_REC + 1;
    send(sv[0], (const char *)&bad_hdr, sizeof(bad_hdr), 0);
    int rr_huge = avx_crypto_tcp_recv_all(&r_ctx, sv[1], rbuf, 4, 100);
    printf("  TCP E2ER zero/huge len rejected  | zero=%d huge=%d -> %s\n", rr_zero, rr_huge,
           (rr_zero < 0 && rr_huge < 0) ? "OK" : "FAIL");

    avx_socket_close(sv[0]);
    avx_socket_close(sv[1]);
    avx_crypto_tcp_destroy(&s_ctx);
    avx_crypto_tcp_destroy(&r_ctx);
}

/* 2. RUDP + FEC Bit-Flip, Truncation, and Forged FEC Injection under ASan */
static void test_rudp_fec_fuzz_and_forged(void) {
    printf("\n=== 2. RUDP + FEC Fuzzing & Forged FEC Injection ===\n");
    avx_socket_t cap_sock = avx_udp_create_socket_bind("127.0.0.1", 0, true);
    avx_socket_t tx_sock = avx_udp_create_socket_bind("127.0.0.1", 0, true);
    avx_socket_t rx_sock = avx_udp_create_socket_bind("127.0.0.1", 0, true);

    struct sockaddr_in cap_sa, rx_sa, tx_sa;
    make_loopback_addr(&cap_sa, get_bound_port(cap_sock));
    make_loopback_addr(&rx_sa, get_bound_port(rx_sock));
    make_loopback_addr(&tx_sa, get_bound_port(tx_sock));

    avx_crypto_rudp_ctx_t kctx;
    avx_crypto_rudp_init_random(&kctx);

    avx_fec_config_t fec_cfg = {.enabled = true, .matrix_d = 4, .matrix_l = 4, .enable_row_fec = true};
    avx_udp_rudp_sender_t *tx = avx_udp_rudp_sender_create(tx_sock, 8);
    avx_udp_rudp_sender_set_fec(tx, &fec_cfg);
    avx_udp_rudp_sender_set_key(tx, kctx.key, kctx.session_salt);

    avx_udp_rudp_receiver_t *rx = avx_udp_rudp_receiver_create(rx_sock);
    avx_udp_rudp_receiver_set_fec(rx, &fec_cfg);
    avx_udp_rudp_receiver_set_key(rx, kctx.key, kctx.session_salt);

    uint8_t payload[600];
    fill_pattern(payload, sizeof(payload), 0x77);
    avx_udp_rudp_send_frame(tx, &cap_sa, 1, 0x41524742, 500, payload, sizeof(payload));
    avx_sleep_ms(5);

    uint8_t captured[4096];
    int cap_len = (int)recv(cap_sock, (char *)captured, sizeof(captured), 0);
    int accepted_corrupt = 0;
    uint8_t out[4096];
    size_t out_len = 0;

    if (cap_len > (int)sizeof(avx_udp_header_t)) {
        for (int pos = 0; pos < cap_len; ++pos) {
            uint8_t mut[4096];
            memcpy(mut, captured, (size_t)cap_len);
            mut[pos] ^= 0x01;
            sendto(cap_sock, (const char *)mut, cap_len, 0, (struct sockaddr *)&rx_sa, sizeof(rx_sa));
        }
        for (int tlen = 0; tlen < cap_len; ++tlen) {
            sendto(cap_sock, (const char *)captured, tlen, 0, (struct sockaddr *)&rx_sa, sizeof(rx_sa));
        }
        /* Forged FEC1 parity packet */
        uint8_t ffec[sizeof(avx_udp_header_t) + 128];
        memset(ffec, 0xBB, sizeof(ffec));
        avx_udp_header_t *fh = (avx_udp_header_t *)ffec;
        memset(fh, 0, sizeof(*fh));
        fh->magic = OAVX_UDP_MAGIC;
        fh->frame_seq = 5;
        fh->frag_idx = 0;
        fh->frag_count = 4;
        fh->fourcc = OAVX_FOURCC_FEC_COLUMN;
        fh->payload_len = 100;
        fh->reserved = AVX_UDP_FLAG_ENCRYPTED;
        sendto(cap_sock, (const char *)ffec, sizeof(ffec), 0, (struct sockaddr *)&rx_sa, sizeof(rx_sa));

        if (avx_udp_rudp_recv_frame(rx, &tx_sa, out, sizeof(out), &out_len, NULL, NULL, 60) == 0) {
            accepted_corrupt = 1;
        }
    }
    printf("  RUDP+FEC fuzz (%d variants)     | accepted=%d -> %s\n", cap_len * 2 + 1, accepted_corrupt,
           (accepted_corrupt == 0) ? "ALL REJECTED (OK)" : "FAIL");

    avx_crypto_rudp_wipe(&kctx);
    avx_udp_rudp_sender_destroy(tx);
    avx_udp_rudp_receiver_destroy(rx);
    avx_socket_close(cap_sock);
    avx_socket_close(tx_sock);
    avx_socket_close(rx_sock);
}

/* 3. Plain OAVX_TRANSPORT_UDP Forged-Bitmap Poisoning + Real Delivery */
static void test_plain_udp_forged_bitmap(void) {
    printf("\n=== 3. Plain UDP Forged-Fragment Bitmap Resilience ===\n");
    avx_socket_t tx_sock = avx_udp_create_socket_bind("127.0.0.1", 0, true);
    avx_socket_t rx_sock = avx_udp_create_socket_bind("127.0.0.1", 0, true);
    avx_socket_t atk_sock = avx_udp_create_socket_bind("127.0.0.1", 0, true);

    struct sockaddr_in rx_sa;
    make_loopback_addr(&rx_sa, get_bound_port(rx_sock));

    avx_crypto_rudp_ctx_t kctx;
    avx_crypto_rudp_init_random(&kctx);

    uint8_t forged[sizeof(avx_udp_header_t) + AVX_UDP_MAX_FRAG_SIZE + AVX_CRYPTO_RUDP_OVERHEAD];
    memset(forged, 0xCC, sizeof(forged));
    avx_udp_header_t *fh = (avx_udp_header_t *)forged;
    memset(fh, 0, sizeof(*fh));
    fh->magic = OAVX_UDP_MAGIC;
    fh->frame_seq = 77;
    fh->frag_idx = 1;
    fh->frag_count = 4;
    fh->fourcc = 0x41524742;
    fh->payload_len = AVX_UDP_MAX_FRAG_SIZE;
    fh->reserved = AVX_UDP_FLAG_ENCRYPTED;

    sendto(atk_sock, (const char *)forged, sizeof(forged), 0, (struct sockaddr *)&rx_sa, sizeof(rx_sa));
    avx_sleep_ms(5);

    uint8_t payload[5000], out[8192];
    fill_pattern(payload, sizeof(payload), 0x33);
    avx_udp_send_frame_e2ee(tx_sock, &rx_sa, 77, 0x41524742, 7700, payload, sizeof(payload), &kctx);

    size_t out_len = 0;
    int r = avx_udp_recv_frame_e2ee(rx_sock, out, sizeof(out), &out_len, NULL, NULL, 150, &kctx);
    bool intact = (r == 0 && out_len == sizeof(payload) && memcmp(out, payload, sizeof(payload)) == 0);
    printf("  Plain UDP forged frag_idx=1      | ret=%d len=%zu intact=%d -> %s\n", r, out_len, intact,
           intact ? "RESILIENT (OK)" : "VULNERABLE");

    avx_crypto_rudp_wipe(&kctx);
    avx_socket_close(atk_sock);
    avx_socket_close(tx_sock);
    avx_socket_close(rx_sock);
}

/* 4. Multi-Client Fanout + Reconnect with PSK under ASan */
static void test_multiclient_and_reconnect(void) {
    printf("\n=== 4. Multi-Client (3 Rx) & Reconnect with PSK ===\n");
    char psk[65];
    oavx_generate_psk(psk, sizeof(psk));

    oavx_context_t *ctx = oavx_context_create();
    oavx_stream_config_t sc = {.name = "MultiE2EE",
                               .direction = OAVX_DIR_TRANSMIT,
                               .clock_sync = false,
                               .transport = OAVX_TRANSPORT_RUDP,
                               .passphrase = psk};
    oavx_stream_t *tx = oavx_stream_open(ctx, &sc);
    const oavx_endpoint_t *ep = oavx_stream_get_endpoint(tx);

    oavx_stream_t *rx[3];
    for (int i = 0; i < 3; ++i) {
        oavx_stream_config_t rc = {.name = "MultiRx",
                                   .endpoint = ep->address,
                                   .direction = OAVX_DIR_RECEIVE,
                                   .color_format = OAVX_COLOR_FORMAT_BGRX_BGRA,
                                   .bandwidth = OAVX_BANDWIDTH_HIGHEST,
                                   .clock_sync = false,
                                   .transport = OAVX_TRANSPORT_RUDP,
                                   .passphrase = psk};
        rx[i] = oavx_stream_open(ctx, &rc);
    }
    oavx_stream_get_connection_count(tx, 1000);

    uint8_t fb[320 * 180 * 4];
    fill_pattern(fb, sizeof(fb), 0x44);
    oavx_video_frame_t vf = {.width = 320,
                             .height = 180,
                             .fourcc = OAVX_FOURCC_VIDEO_TYPE_BGRA,
                             .scan_type = OAVX_SCAN_PROGRESSIVE,
                             .planes = {fb},
                             .strides = {320 * 4},
                             .framerate = {30, 1}};

    bool got[3] = {false, false, false};
    for (int f = 0; f < 12 && !(got[0] && got[1] && got[2]); ++f) {
        vf.pts_ns = (uint64_t)(f + 1) * 33333333ULL;
        oavx_stream_send_video(tx, &vf);
        for (int i = 0; i < 3; ++i) {
            if (!got[i]) {
                oavx_video_frame_t out = {0};
                if (oavx_stream_receive(rx[i], &out, NULL, NULL, 60) == OAVX_FRAME_TYPE_VIDEO) {
                    got[i] = true;
                    oavx_stream_release_video(rx[i], &out);
                }
            }
        }
    }
    printf("  3x RUDP PSK receivers            | got=[%d,%d,%d] -> %s\n", got[0], got[1], got[2],
           (got[0] && got[1] && got[2]) ? "OK" : "FAIL");

    /* Close rx[0], open a fresh rx_reconn -> must negotiate new X25519 + receive frames */
    oavx_stream_close(rx[0]);
    oavx_stream_config_t rc2 = {.name = "ReconnRx",
                                .endpoint = ep->address,
                                .direction = OAVX_DIR_RECEIVE,
                                .color_format = OAVX_COLOR_FORMAT_BGRX_BGRA,
                                .bandwidth = OAVX_BANDWIDTH_HIGHEST,
                                .clock_sync = false,
                                .transport = OAVX_TRANSPORT_RUDP,
                                .passphrase = psk};
    oavx_stream_t *rx_reconn = oavx_stream_open(ctx, &rc2);
    bool got_reconn = false;
    for (int f = 0; f < 10 && !got_reconn; ++f) {
        vf.pts_ns = (uint64_t)(f + 20) * 33333333ULL;
        oavx_stream_send_video(tx, &vf);
        oavx_video_frame_t out = {0};
        if (oavx_stream_receive(rx_reconn, &out, NULL, NULL, 80) == OAVX_FRAME_TYPE_VIDEO) {
            got_reconn = true;
            oavx_stream_release_video(rx_reconn, &out);
        }
    }
    printf("  Reconnect with fresh X25519      | got=%d -> %s\n", got_reconn, got_reconn ? "OK" : "FAIL");

    oavx_stream_close(rx_reconn);
    oavx_stream_close(rx[1]);
    oavx_stream_close(rx[2]);
    oavx_stream_close(tx);
    oavx_context_destroy(ctx);
}

int main(void) {
    avx_platform_sockets_init();
    test_tcp_and_auth_corners();
    test_rudp_fec_fuzz_and_forged();
    test_plain_udp_forged_bitmap();
    test_multiclient_and_reconnect();
    avx_platform_sockets_cleanup();
    return 0;
}
