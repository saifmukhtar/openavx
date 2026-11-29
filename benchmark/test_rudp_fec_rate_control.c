/*
 * SPDX-License-Identifier: AGPL-3.0-or-later WITH Classpath-exception-2.0
 * Copyright (c) 2026 Saif Mukhtar
 */

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <math.h>
#include "openavx.h"
#include "avx_platform.h"
#include "avx_udp.h"
#include "avx_rate_control.h"

/* Internal accessor from src/avx_send.c */
struct avx_rate_controller_t *avx_tx_get_rate_controller(void *p_instance);

static void sleep_ms(int ms) {
    avx_sleep_ms((uint32_t)ms);
}

static uint16_t get_sock_port(avx_socket_t s) {
    struct sockaddr_in sin;
    avx_socklen_t len = sizeof(sin);
    if (getsockname(s, (struct sockaddr *)&sin, &len) == 0) {
        return ntohs(sin.sin_port);
    }
    return 0;
}

typedef struct {
    avx_udp_rudp_receiver_t *rx;
    struct sockaddr_storage peer_addr;
    size_t frame_bytes;
    int expected_frames;
    int recv_frames;
    int exact_frames;
    volatile bool stop;
} raw_fec_rx_t;

static void *raw_fec_rx_worker(void *arg) {
    raw_fec_rx_t *ctx = (raw_fec_rx_t *)arg;
    uint8_t *buf = (uint8_t *)malloc(ctx->frame_bytes + 4096);
    while (!ctx->stop && ctx->recv_frames < ctx->expected_frames) {
        size_t sz = 0;
        uint32_t fourcc = 0;
        int64_t tc = 0;
        if (avx_udp_rudp_recv_frame(ctx->rx, &ctx->peer_addr, buf, ctx->frame_bytes + 4096, &sz, &fourcc, &tc, 50) ==
            0) {
            ctx->recv_frames++;
            if (sz == ctx->frame_bytes && buf[0] == (uint8_t)(tc & 0xFF) && buf[sz - 1] == (uint8_t)((tc + 7) & 0xFF)) {
                ctx->exact_frames++;
            }
        }
    }
    free(buf);
    return NULL;
}

static void run_raw_rudp_fec_test(const char *label, bool fec_on, size_t frame_bytes, int n_frames) {
    avx_socket_t rx_sock = avx_udp_create_socket(0, false);
    avx_socket_t tx_sock = avx_udp_create_socket(0, false);
    uint16_t rx_port = get_sock_port(rx_sock);
    uint16_t tx_port = get_sock_port(tx_sock);

    struct sockaddr_in rx_addr = {.sin_family = AF_INET, .sin_port = htons(rx_port)};
    inet_pton(AF_INET, "127.0.0.1", &rx_addr.sin_addr);
    struct sockaddr_in tx_addr = {.sin_family = AF_INET, .sin_port = htons(tx_port)};
    inet_pton(AF_INET, "127.0.0.1", &tx_addr.sin_addr);

    avx_udp_rudp_sender_t *sender = avx_udp_rudp_sender_create(tx_sock, 16);
    avx_udp_rudp_receiver_t *receiver = avx_udp_rudp_receiver_create(rx_sock);

    if (fec_on) {
        avx_fec_config_t fcfg = {.enabled = true, .matrix_d = 10, .matrix_l = 5};
        avx_udp_rudp_sender_set_fec(sender, &fcfg);
    }

    raw_fec_rx_t rx_ctx = {.rx = receiver, .frame_bytes = frame_bytes, .expected_frames = n_frames};
    memcpy(&rx_ctx.peer_addr, &tx_addr, sizeof(tx_addr));

    avx_thread_t th;
    avx_thread_create(&th, raw_fec_rx_worker, &rx_ctx);

    uint8_t *payload = (uint8_t *)malloc(frame_bytes);
    for (int f = 0; f < n_frames; ++f) {
        memset(payload, (uint8_t)(f & 0xFF), frame_bytes);
        payload[frame_bytes - 1] = (uint8_t)((f + 7) & 0xFF);
        avx_udp_rudp_send_frame(sender, &rx_addr, (uint32_t)f, 0x30514853, (int64_t)f, payload, frame_bytes);
        avx_udp_rudp_sender_service_nacks(sender);
        sleep_ms(25);
    }

    /* Pump NACKs for tail recovery */
    for (int p = 0; p < 15 && rx_ctx.recv_frames < n_frames; ++p) {
        avx_udp_rudp_sender_service_nacks(sender);
        sleep_ms(25);
    }
    rx_ctx.stop = true;
    avx_thread_join(th);

    avx_rudp_telemetry_t tx_t = {0}, rx_t = {0};
    avx_udp_rudp_sender_get_telemetry(sender, &tx_t);
    avx_udp_rudp_receiver_get_telemetry(receiver, &rx_t);

    printf("  %-22s | fec=%s | sz=%4zuKB | frames=%2d/%2d exact=%2d | retx=%4llu recov=%4llu srtt=%2ums\n", label,
           fec_on ? "ON " : "OFF", frame_bytes / 1024, rx_ctx.recv_frames, n_frames, rx_ctx.exact_frames,
           (unsigned long long)tx_t.packets_retransmitted, (unsigned long long)rx_t.packets_recovered, tx_t.srtt_ms);

    free(payload);
    avx_udp_rudp_receiver_destroy(receiver);
    avx_udp_rudp_sender_destroy(sender);
    avx_socket_close(rx_sock);
    avx_socket_close(tx_sock);
}

typedef struct {
    oavx_stream_t *rx;
    volatile bool stop;
    int recv_frames;
    int decode_ok;
} stream_rx_t;

static void *stream_rx_worker(void *arg) {
    stream_rx_t *st = (stream_rx_t *)arg;
    while (!st->stop) {
        oavx_video_frame_t vf;
        memset(&vf, 0, sizeof(vf));
        if (oavx_stream_receive(st->rx, &vf, NULL, NULL, 30) == OAVX_FRAME_TYPE_VIDEO) {
            st->recv_frames++;
            if (vf.width > 0 && vf.height > 0 && vf.planes[0]) {
                st->decode_ok++;
            }
            oavx_stream_release_video(st->rx, &vf);
        }
    }
    return NULL;
}

static void run_stream_rate_control_test(oavx_context_t *ctx, const char *label, uint32_t w, uint32_t h, uint32_t codec,
                                         uint32_t bitrate_kbps, int n_frames) {
    oavx_stream_config_t tx_cfg = {.name = label,
                                   .direction = OAVX_DIR_TRANSMIT,
                                   .clock_sync = false,
                                   .transport = OAVX_TRANSPORT_RUDP,
                                   .keyframe_interval = 30};
    oavx_stream_t *tx = oavx_stream_open(ctx, &tx_cfg);
    oavx_stream_set_video_compression(tx, codec, bitrate_kbps);

    const oavx_endpoint_t *ep = oavx_stream_get_endpoint(tx);
    oavx_stream_config_t rx_cfg = {.name = "RcRx",
                                   .endpoint = ep->address,
                                   .direction = OAVX_DIR_RECEIVE,
                                   .color_format = OAVX_COLOR_FORMAT_BGRX_BGRA,
                                   .bandwidth = OAVX_BANDWIDTH_HIGHEST,
                                   .clock_sync = false,
                                   .transport = OAVX_TRANSPORT_RUDP};
    oavx_stream_t *rx = oavx_stream_open(ctx, &rx_cfg);
    oavx_stream_get_connection_count(tx, 1000);

    stream_rx_t st = {.rx = rx, .stop = false};
    avx_thread_t th;
    avx_thread_create(&th, stream_rx_worker, &st);

    uint8_t *bgra = (uint8_t *)malloc((size_t)w * h * 4);
    for (int f = 0; f < n_frames; ++f) {
        /* Moving gradient so H.264 / SHQ2 produces realistic inter/intra sizes */
        for (uint32_t y = 0; y < h; ++y) {
            uint8_t v = (uint8_t)((y + f * 5) & 0xFF);
            memset(bgra + (size_t)y * w * 4, v, (size_t)w * 4);
        }
        oavx_video_frame_t vf = {.width = w,
                                 .height = h,
                                 .fourcc = OAVX_FOURCC_VIDEO_TYPE_BGRA,
                                 .scan_type = OAVX_SCAN_PROGRESSIVE,
                                 .planes = {bgra},
                                 .strides = {w * 4},
                                 .framerate = {30, 1},
                                 .pts_ns = (int64_t)(f + 1) * 33333333LL};
        oavx_stream_send_video(tx, &vf);
        sleep_ms(33);
    }

    sleep_ms(300);
    oavx_telemetry_t telem = {0};
    oavx_stream_get_telemetry(tx, &telem);

    st.stop = true;
    avx_thread_join(th);

    printf("  %-22s | sent=%3d recv=%3d decoded=%3d | cong=%u bitrate=%.2fMbps fps=%.1f\n", label, n_frames,
           st.recv_frames, st.decode_ok, telem.congestion_level, telem.bitrate_mbps, telem.fps);

    free(bgra);
    oavx_stream_close(rx);
    oavx_stream_close(tx);
}

int main(int argc, char **argv) {
    avx_platform_sockets_init();
    const char *profile = (argc > 1) ? argv[1] : "baseline";
    printf("=== 1. Raw RUDP Fragmentation + 2D FEC (%s) ===\n", profile);
    run_raw_rudp_fec_test("RUDP_350KB_NO_FEC", false, 350 * 1024, 25);
    run_raw_rudp_fec_test("RUDP_350KB_2D_FEC", true, 350 * 1024, 25);
    run_raw_rudp_fec_test("RUDP_1.2MB_NO_FEC", false, 1200 * 1024, 20);
    run_raw_rudp_fec_test("RUDP_1.2MB_2D_FEC", true, 1200 * 1024, 20);

    oavx_context_t *ctx = oavx_context_create();
    if (!ctx) {
        avx_platform_sockets_cleanup();
        return 1;
    }
    printf("\n=== 2. Stream Video + Rate Control (%s) ===\n", profile);
    run_stream_rate_control_test(ctx, "RUDP_1080P_H264", 1920, 1080, OAVX_FOURCC_VIDEO_TYPE_H264, 6000, 90);
    run_stream_rate_control_test(ctx, "RUDP_720P_SHQ2", 1280, 720, OAVX_FOURCC_VIDEO_TYPE_SHQ2, 0, 60);
    oavx_context_destroy(ctx);
    avx_platform_sockets_cleanup();
    return 0;
}
