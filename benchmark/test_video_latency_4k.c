/*
 * SPDX-License-Identifier: AGPL-3.0-or-later WITH Classpath-exception-2.0
 * Copyright (c) 2026 Saif Mukhtar
 */

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include "openavx.h"
#include "avx_platform.h"

static int64_t now_ns_mono(void) {
    return (int64_t)avx_time_ns();
}

static void sleep_ms(int ms) {
    avx_sleep_ms((uint32_t)ms);
}

static int cmp_double(const void *a, const void *b) {
    double da = *(const double *)a;
    double db = *(const double *)b;
    return (da > db) - (da < db);
}

typedef struct {
    oavx_stream_t *rx;
    avx_mutex_t mu;
    int stop;
    int count;
    int max_count;
    double *lats_ms;
    uint32_t last_w, last_h, last_fourcc;
} vid_rx_t;

static void *vid_rx_worker(void *arg) {
    vid_rx_t *vc = (vid_rx_t *)arg;
    while (1) {
        avx_mutex_lock(&vc->mu);
        int st = vc->stop;
        avx_mutex_unlock(&vc->mu);
        if (st) break;
        oavx_video_frame_t vf;
        memset(&vf, 0, sizeof(vf));
        if (oavx_stream_receive(vc->rx, &vf, NULL, NULL, 20) == OAVX_FRAME_TYPE_VIDEO) {
            int64_t t_rx = now_ns_mono();
            if (vf.pts_ns > 0 && vc->count < vc->max_count) {
                vc->lats_ms[vc->count++] = (double)(t_rx - vf.pts_ns) / 1e6;
                vc->last_w = vf.width;
                vc->last_h = vf.height;
                vc->last_fourcc = vf.fourcc;
            }
            oavx_stream_release_video(vc->rx, &vf);
        }
    }
    return NULL;
}

static void bench_video(oavx_context_t *ctx, const char *label, uint32_t w, uint32_t h,
                        oavx_fourcc_video_type_e in_fourcc, uint32_t codec, uint32_t bitrate_kbps,
                        oavx_color_format_e rx_fmt, oavx_transport_e transport, const char *passphrase, int warmup,
                        int n_frames, int pace_ms) {
    oavx_stream_config_t tx_cfg = {.name = label,
                                   .direction = OAVX_DIR_TRANSMIT,
                                   .clock_sync = false,
                                   .transport = transport,
                                   .passphrase = passphrase,
                                   .keyframe_interval = 30};
    oavx_stream_t *tx = oavx_stream_open(ctx, &tx_cfg);
    if (!tx) {
        printf("  %-24s | tx open FAIL\n", label);
        return;
    }
    if (codec != 0) {
        oavx_stream_set_video_compression(tx, codec, bitrate_kbps);
    }

    const oavx_endpoint_t *ep = oavx_stream_get_endpoint(tx);
    oavx_stream_config_t rx_cfg = {.name = "VidLatRx",
                                   .endpoint = ep->address,
                                   .direction = OAVX_DIR_RECEIVE,
                                   .color_format = rx_fmt,
                                   .bandwidth = OAVX_BANDWIDTH_HIGHEST,
                                   .clock_sync = false,
                                   .transport = transport,
                                   .passphrase = passphrase};
    oavx_stream_t *rx = oavx_stream_open(ctx, &rx_cfg);
    if (!rx) {
        printf("  %-24s | rx open FAIL\n", label);
        oavx_stream_close(tx);
        return;
    }
    oavx_stream_get_connection_count(tx, 1000);

    double *lats = (double *)calloc((size_t)n_frames, sizeof(double));
    vid_rx_t vc = {.rx = rx, .stop = 0, .count = 0, .max_count = n_frames, .lats_ms = lats};
    avx_mutex_init(&vc.mu);
    avx_thread_t th;
    avx_thread_create(&th, vid_rx_worker, &vc);

    size_t plane_sz = (in_fourcc == OAVX_FOURCC_VIDEO_TYPE_UYVY) ? (size_t)w * h * 2 : (size_t)w * h * 4;
    uint8_t *buf = (uint8_t *)malloc(plane_sz);
    for (size_t i = 0; i < plane_sz; i += 4) {
        buf[i] = (uint8_t)(i & 0xFF);
        if (i + 1 < plane_sz) buf[i + 1] = 0x80;
    }

    size_t stride0 = (in_fourcc == OAVX_FOURCC_VIDEO_TYPE_UYVY || in_fourcc == OAVX_FOURCC_VIDEO_TYPE_P216)
                         ? (size_t)w * 2
                         : (size_t)w * 4;
    uint8_t *plane1 = (in_fourcc == OAVX_FOURCC_VIDEO_TYPE_P216) ? (buf + (size_t)w * h * 2) : NULL;
    size_t stride1 = (in_fourcc == OAVX_FOURCC_VIDEO_TYPE_P216) ? (size_t)w * 2 : 0;

    for (int k = 0; k < warmup; ++k) {
        oavx_video_frame_t vf = {.width = w,
                                 .height = h,
                                 .fourcc = in_fourcc,
                                 .scan_type = OAVX_SCAN_PROGRESSIVE,
                                 .planes = {buf, plane1},
                                 .strides = {stride0, stride1},
                                 .framerate = {30, 1},
                                 .pts_ns = 0};
        oavx_stream_send_video(tx, &vf);
        sleep_ms(pace_ms);
    }
    sleep_ms(100);

    int64_t t_start = now_ns_mono();
    for (int k = 0; k < n_frames; ++k) {
        /* Slight variation per frame so encoders don't skip */
        buf[0] = (uint8_t)(k & 0xFF);
        oavx_video_frame_t vf = {.width = w,
                                 .height = h,
                                 .fourcc = in_fourcc,
                                 .scan_type = OAVX_SCAN_PROGRESSIVE,
                                 .planes = {buf, plane1},
                                 .strides = {stride0, stride1},
                                 .framerate = {30, 1},
                                 .pts_ns = now_ns_mono()};
        oavx_stream_send_video(tx, &vf);
        sleep_ms(pace_ms);
    }
    int64_t t_end = now_ns_mono();

    sleep_ms(400);
    avx_mutex_lock(&vc.mu);
    vc.stop = 1;
    avx_mutex_unlock(&vc.mu);
    avx_thread_join(th);

    int n = vc.count;
    if (n == 0) {
        printf("  %-24s | %4ux%-4u | n= 0/%2d (NO FRAMES)\n", label, w, h, n_frames);
    } else {
        qsort(lats, (size_t)n, sizeof(double), cmp_double);
        double p50 = lats[n / 2];
        double p95 = lats[(n * 95) / 100];
        double p99 = lats[(n * 99) / 100];
        double pmax = lats[n - 1];
        double wall_s = (double)(t_end - t_start) / 1e9;
        printf(
            "  %-24s | %4ux%-4u | n=%2d/%2d | p50=%6.2f ms | p95=%6.2f ms | p99=%6.2f ms | max=%6.2f ms | fps=%.1f\n",
            label, w, h, n, n_frames, p50, p95, p99, pmax, (double)n / wall_s);
    }

    free(buf);
    free(lats);
    avx_mutex_destroy(&vc.mu);
    oavx_stream_close(rx);
    oavx_stream_close(tx);
}

int main(void) {
    oavx_context_t *ctx = oavx_context_create();
    if (!ctx) return 1;

    printf("=== 1. 1080p End-to-End Video Loopback Latency ===\n");
    bench_video(ctx, "TCP_1080P_UYVY_RAW", 1920, 1080, OAVX_FOURCC_VIDEO_TYPE_UYVY, 0, 0, OAVX_COLOR_FORMAT_FASTEST,
                OAVX_TRANSPORT_TCP, NULL, 5, 50, 16);
    bench_video(ctx, "TCP_1080P_BGRA_RAW", 1920, 1080, OAVX_FOURCC_VIDEO_TYPE_BGRA, 0, 0, OAVX_COLOR_FORMAT_FASTEST,
                OAVX_TRANSPORT_TCP, NULL, 5, 50, 16);
    bench_video(ctx, "TCP_1080P_SHQ2", 1920, 1080, OAVX_FOURCC_VIDEO_TYPE_BGRA, OAVX_FOURCC_VIDEO_TYPE_SHQ2, 0,
                OAVX_COLOR_FORMAT_BGRX_BGRA, OAVX_TRANSPORT_TCP, NULL, 5, 40, 25);
    bench_video(ctx, "TCP_1080P_H264", 1920, 1080, OAVX_FOURCC_VIDEO_TYPE_BGRA, OAVX_FOURCC_VIDEO_TYPE_H264, 8000,
                OAVX_COLOR_FORMAT_BGRX_BGRA, OAVX_TRANSPORT_TCP, NULL, 5, 40, 25);
    bench_video(ctx, "TCP_1080P_HEVC", 1920, 1080, OAVX_FOURCC_VIDEO_TYPE_BGRA, OAVX_FOURCC_VIDEO_TYPE_HEVC, 8000,
                OAVX_COLOR_FORMAT_BGRX_BGRA, OAVX_TRANSPORT_TCP, NULL, 5, 40, 25);
    bench_video(ctx, "RUDP_1080P_H264", 1920, 1080, OAVX_FOURCC_VIDEO_TYPE_BGRA, OAVX_FOURCC_VIDEO_TYPE_H264, 8000,
                OAVX_COLOR_FORMAT_BGRX_BGRA, OAVX_TRANSPORT_RUDP, NULL, 5, 40, 25);
    bench_video(ctx, "RUDP_E2EE_1080P_H264", 1920, 1080, OAVX_FOURCC_VIDEO_TYPE_BGRA, OAVX_FOURCC_VIDEO_TYPE_H264, 8000,
                OAVX_COLOR_FORMAT_BGRX_BGRA, OAVX_TRANSPORT_RUDP, "vid-e2ee-key", 5, 40, 25);
    bench_video(ctx, "RUDP_E2EE_1080P_SHQ2", 1920, 1080, OAVX_FOURCC_VIDEO_TYPE_BGRA, OAVX_FOURCC_VIDEO_TYPE_SHQ2, 0,
                OAVX_COLOR_FORMAT_BGRX_BGRA, OAVX_TRANSPORT_RUDP, "vid-e2ee-key", 5, 40, 25);

    printf("\n=== 2. 4K (3840x2160) Stress & Large-Frame RUDP ===\n");
    bench_video(ctx, "TCP_4K_H264", 3840, 2160, OAVX_FOURCC_VIDEO_TYPE_BGRA, OAVX_FOURCC_VIDEO_TYPE_H264, 20000,
                OAVX_COLOR_FORMAT_BGRX_BGRA, OAVX_TRANSPORT_TCP, NULL, 3, 15, 33);
    bench_video(ctx, "TCP_4K_HEVC_10BIT", 3840, 2160, OAVX_FOURCC_VIDEO_TYPE_P216, OAVX_FOURCC_VIDEO_TYPE_HEVC, 25000,
                OAVX_COLOR_FORMAT_P216, OAVX_TRANSPORT_TCP, NULL, 3, 15, 50);
    bench_video(ctx, "TCP_4K_SHQ2", 3840, 2160, OAVX_FOURCC_VIDEO_TYPE_BGRA, OAVX_FOURCC_VIDEO_TYPE_SHQ2, 0,
                OAVX_COLOR_FORMAT_BGRX_BGRA, OAVX_TRANSPORT_TCP, NULL, 3, 15, 50);
    bench_video(ctx, "RUDP_4K_H264", 3840, 2160, OAVX_FOURCC_VIDEO_TYPE_BGRA, OAVX_FOURCC_VIDEO_TYPE_H264, 20000,
                OAVX_COLOR_FORMAT_BGRX_BGRA, OAVX_TRANSPORT_RUDP, NULL, 3, 15, 33);
    bench_video(ctx, "RUDP_4K_UYVY_16MB", 3840, 2160, OAVX_FOURCC_VIDEO_TYPE_UYVY, 0, 0, OAVX_COLOR_FORMAT_FASTEST,
                OAVX_TRANSPORT_RUDP, NULL, 2, 5, 80);
    bench_video(ctx, "RUDP_4K_BGRA_33MB", 3840, 2160, OAVX_FOURCC_VIDEO_TYPE_BGRA, 0, 0, OAVX_COLOR_FORMAT_FASTEST,
                OAVX_TRANSPORT_RUDP, NULL, 2, 5, 80);

    oavx_context_destroy(ctx);
    return 0;
}
