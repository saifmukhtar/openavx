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

static double now_ms(void) {
    return (double)avx_time_ns() / 1e6;
}

static void fill_smooth_bgra(uint8_t *buf, uint32_t w, uint32_t h, uint32_t frame_idx) {
    for (uint32_t y = 0; y < h; ++y) {
        for (uint32_t x = 0; x < w; ++x) {
            size_t i = ((size_t)y * w + x) * 4;
            uint8_t r = (uint8_t)(((x + frame_idx * 7) * 255) / (w > 1 ? w - 1 : 1));
            uint8_t g = (uint8_t)(((y + frame_idx * 5) * 255) / (h > 1 ? h - 1 : 1));
            uint8_t b = (uint8_t)(((x + y + frame_idx * 3) * 127) / (w + h));
            uint8_t a = (uint8_t)((x * 255) / (w > 1 ? w - 1 : 1));
            buf[i + 0] = b;
            buf[i + 1] = g;
            buf[i + 2] = r;
            buf[i + 3] = a;
        }
    }
}

static void fill_sharp_bars_bgra(uint8_t *buf, uint32_t w, uint32_t h) {
    static const uint8_t bars[8][3] = {{235, 235, 235}, {235, 235, 16}, {16, 235, 235}, {16, 235, 16},
                                       {235, 16, 235},  {235, 16, 16},  {16, 16, 235},  {16, 16, 16}};
    for (uint32_t y = 0; y < h; ++y) {
        for (uint32_t x = 0; x < w; ++x) {
            size_t i = ((size_t)y * w + x) * 4;
            if (y < (h * 3) / 4) {
                int bar = (int)((x * 8) / w);
                if (bar > 7) bar = 7;
                buf[i + 0] = bars[bar][2];
                buf[i + 1] = bars[bar][1];
                buf[i + 2] = bars[bar][0];
            } else {
                /* 1-px high-frequency checkerboard */
                uint8_t v = ((x ^ y) & 1) ? 235 : 16;
                buf[i + 0] = v;
                buf[i + 1] = v;
                buf[i + 2] = v;
            }
            buf[i + 3] = (uint8_t)((x * 255) / (w > 1 ? w - 1 : 1));
        }
    }
}

static void compute_psnr_bgra(const uint8_t *ref, const uint8_t *out, uint32_t w, uint32_t h, double *out_rgb_psnr,
                              double *out_a_psnr, int *out_max_rgb_err) {
    double mse_rgb = 0.0, mse_a = 0.0;
    int max_err = 0;
    size_t n = (size_t)w * h;
    for (size_t p = 0; p < n; ++p) {
        for (int c = 0; c < 3; ++c) {
            int d = (int)out[p * 4 + c] - (int)ref[p * 4 + c];
            if (abs(d) > max_err) max_err = abs(d);
            mse_rgb += (double)(d * d);
        }
        int da = (int)out[p * 4 + 3] - (int)ref[p * 4 + 3];
        mse_a += (double)(da * da);
    }
    mse_rgb /= (double)(n * 3);
    mse_a /= (double)n;
    *out_rgb_psnr = (mse_rgb == 0.0) ? 999.0 : 10.0 * log10((255.0 * 255.0) / mse_rgb);
    *out_a_psnr = (mse_a == 0.0) ? 999.0 : 10.0 * log10((255.0 * 255.0) / mse_a);
    *out_max_rgb_err = max_err;
}

static void run_shq_case(oavx_context_t *ctx, const char *label, uint32_t fourcc, uint8_t quality, uint32_t w,
                         uint32_t h, bool sharp_bars, bool has_alpha) {
    oavx_stream_config_t tx_cfg = {
        .name = label, .direction = OAVX_DIR_TRANSMIT, .clock_sync = false, .transport = OAVX_TRANSPORT_TCP};
    oavx_stream_t *tx = oavx_stream_open(ctx, &tx_cfg);
    oavx_stream_set_video_compression(tx, fourcc, 0);
    oavx_stream_set_video_quality(tx, quality);

    const oavx_endpoint_t *ep = oavx_stream_get_endpoint(tx);
    oavx_stream_config_t rx_cfg = {.name = "ShqRx",
                                   .endpoint = ep->address,
                                   .direction = OAVX_DIR_RECEIVE,
                                   .color_format = OAVX_COLOR_FORMAT_BGRX_BGRA,
                                   .bandwidth = OAVX_BANDWIDTH_HIGHEST,
                                   .clock_sync = false,
                                   .transport = OAVX_TRANSPORT_TCP};
    oavx_stream_t *rx = oavx_stream_open(ctx, &rx_cfg);
    oavx_stream_get_connection_count(tx, 1000);

    uint8_t *bgra = (uint8_t *)malloc((size_t)w * h * 4);
    if (sharp_bars)
        fill_sharp_bars_bgra(bgra, w, h);
    else
        fill_smooth_bgra(bgra, w, h, 0);

    oavx_video_frame_t vf = {.width = w,
                             .height = h,
                             .fourcc = OAVX_FOURCC_VIDEO_TYPE_BGRA,
                             .scan_type = OAVX_SCAN_PROGRESSIVE,
                             .planes = {bgra},
                             .strides = {w * 4},
                             .framerate = {60, 1},
                             .pts_ns = 1000000ULL};

    double t0 = now_ms();
    oavx_stream_send_video(tx, &vf);

    oavx_video_frame_t out;
    memset(&out, 0, sizeof(out));
    bool got = (oavx_stream_receive(rx, &out, NULL, NULL, 1500) == OAVX_FRAME_TYPE_VIDEO);
    double dt = now_ms() - t0;

    if (!got || !out.planes[0] || out.width != w || out.height != h) {
        printf("  %-30s | FAIL got=%d (%ux%u)\n", label, got, out.width, out.height);
    } else {
        double rgb_psnr = 0.0, a_psnr = 0.0;
        int max_err = 0;
        /* Handle stride if padded */
        uint8_t *packed_out = (uint8_t *)malloc((size_t)w * h * 4);
        for (uint32_t y = 0; y < h; ++y) {
            memcpy(packed_out + (size_t)y * w * 4, out.planes[0] + (size_t)y * out.strides[0], w * 4);
        }
        compute_psnr_bgra(bgra, packed_out, w, h, &rgb_psnr, &a_psnr, &max_err);
        printf("  %-30s | %4ux%-4u q=%2u | %5.2f ms | RGB=%6.2f dB (max=%3d) | A=%s\n", label, w, h, quality, dt,
               rgb_psnr, max_err, has_alpha ? (a_psnr > 900.0 ? "inf" : "lossy") : "N/A");
        if (has_alpha && a_psnr <= 900.0) {
            printf("     -> Alpha PSNR = %.2f dB\n", a_psnr);
        }
        if (max_err > 30) {
            double top_psnr = 0.0, bot_psnr = 0.0, dummy_a = 0.0;
            int top_max = 0, bot_max = 0;
            uint32_t split_y = (h * 3) / 4;
            compute_psnr_bgra(bgra, packed_out, w, split_y, &top_psnr, &dummy_a, &top_max);
            compute_psnr_bgra(bgra + (size_t)split_y * w * 4, packed_out + (size_t)split_y * w * 4, w, h - split_y,
                              &bot_psnr, &dummy_a, &bot_max);
            printf("     -> bars(top 3/4)=%.2f dB (max=%d) | checker(bot 1/4)=%.2f dB (max=%d)\n", top_psnr, top_max,
                   bot_psnr, bot_max);
            int printed = 0;
            for (uint32_t yy = 0; yy < h && printed < 6; ++yy) {
                for (uint32_t xx = 0; xx < w && printed < 6; ++xx) {
                    size_t idx = ((size_t)yy * w + xx) * 4;
                    int db = abs((int)packed_out[idx + 0] - (int)bgra[idx + 0]);
                    int dg = abs((int)packed_out[idx + 1] - (int)bgra[idx + 1]);
                    int dr = abs((int)packed_out[idx + 2] - (int)bgra[idx + 2]);
                    if (db > 30 || dg > 30 || dr > 30) {
                        printf("        @(%4u,%4u) ref=(%3u,%3u,%3u) out=(%3u,%3u,%3u)\n", xx, yy, bgra[idx + 2],
                               bgra[idx + 1], bgra[idx + 0], packed_out[idx + 2], packed_out[idx + 1],
                               packed_out[idx + 0]);
                        printed++;
                    }
                }
            }
        }
        free(packed_out);
        oavx_stream_release_video(rx, &out);
    }

    free(bgra);
    oavx_stream_close(rx);
    oavx_stream_close(tx);
}

static void run_motion_test(oavx_context_t *ctx, uint32_t fourcc, const char *label) {
    const uint32_t w = 1280, h = 720;
    oavx_stream_config_t tx_cfg = {
        .name = label, .direction = OAVX_DIR_TRANSMIT, .clock_sync = false, .transport = OAVX_TRANSPORT_TCP};
    oavx_stream_t *tx = oavx_stream_open(ctx, &tx_cfg);
    oavx_stream_set_video_compression(tx, fourcc, 0);
    oavx_stream_set_video_quality(tx, 96);

    const oavx_endpoint_t *ep = oavx_stream_get_endpoint(tx);
    oavx_stream_config_t rx_cfg = {.name = "ShqMotRx",
                                   .endpoint = ep->address,
                                   .direction = OAVX_DIR_RECEIVE,
                                   .color_format = OAVX_COLOR_FORMAT_BGRX_BGRA,
                                   .bandwidth = OAVX_BANDWIDTH_HIGHEST,
                                   .clock_sync = false,
                                   .transport = OAVX_TRANSPORT_TCP};
    oavx_stream_t *rx = oavx_stream_open(ctx, &rx_cfg);
    oavx_stream_get_connection_count(tx, 1000);

    uint8_t *bgra = (uint8_t *)malloc((size_t)w * h * 4);
    int recv_cnt = 0;
    double min_psnr = 999.0, sum_psnr = 0.0;
    double t0 = now_ms();

    for (uint32_t f = 0; f < 20; ++f) {
        fill_smooth_bgra(bgra, w, h, f);
        oavx_video_frame_t vf = {.width = w,
                                 .height = h,
                                 .fourcc = OAVX_FOURCC_VIDEO_TYPE_BGRA,
                                 .scan_type = OAVX_SCAN_PROGRESSIVE,
                                 .planes = {bgra},
                                 .strides = {w * 4},
                                 .framerate = {60, 1},
                                 .pts_ns = (uint64_t)(f + 1) * 16666666ULL};
        oavx_stream_send_video(tx, &vf);

        oavx_video_frame_t out;
        memset(&out, 0, sizeof(out));
        if (oavx_stream_receive(rx, &out, NULL, NULL, 1000) == OAVX_FRAME_TYPE_VIDEO) {
            double rgb_psnr = 0.0, a_psnr = 0.0;
            int max_err = 0;
            compute_psnr_bgra(bgra, out.planes[0], w, h, &rgb_psnr, &a_psnr, &max_err);
            if (rgb_psnr < min_psnr) min_psnr = rgb_psnr;
            sum_psnr += rgb_psnr;
            recv_cnt++;
            oavx_stream_release_video(rx, &out);
        }
    }
    double dt = now_ms() - t0;
    printf("  %-18s | 20f @ 720p | recv=%2d/20 | avg_psnr=%.2f dB min=%.2f dB | total=%.1f ms (%.2f ms/f)\n", label,
           recv_cnt, recv_cnt ? sum_psnr / recv_cnt : 0.0, min_psnr, dt, dt / 20.0);

    free(bgra);
    oavx_stream_close(rx);
    oavx_stream_close(tx);
}

int main(void) {
    oavx_context_t *ctx = oavx_context_create();
    if (!ctx) return 1;

    printf("=== 1. SpeedHQ Quality Sweep (1080p Smooth Gradient vs Sharp Bars+Checker) ===\n");
    run_shq_case(ctx, "SHQ2_smooth_q50", OAVX_FOURCC_VIDEO_TYPE_SHQ2, 50, 1920, 1080, false, false);
    run_shq_case(ctx, "SHQ2_smooth_q80", OAVX_FOURCC_VIDEO_TYPE_SHQ2, 80, 1920, 1080, false, false);
    run_shq_case(ctx, "SHQ2_smooth_q96", OAVX_FOURCC_VIDEO_TYPE_SHQ2, 96, 1920, 1080, false, false);
    run_shq_case(ctx, "SHQ2_smooth_q98", OAVX_FOURCC_VIDEO_TYPE_SHQ2, 98, 1920, 1080, false, false);
    run_shq_case(ctx, "SHQ2_sharp_q50", OAVX_FOURCC_VIDEO_TYPE_SHQ2, 50, 1920, 1080, true, false);
    run_shq_case(ctx, "SHQ2_sharp_q96", OAVX_FOURCC_VIDEO_TYPE_SHQ2, 96, 1920, 1080, true, false);
    run_shq_case(ctx, "SHQ2_sharp_q98", OAVX_FOURCC_VIDEO_TYPE_SHQ2, 98, 1920, 1080, true, false);
    run_shq_case(ctx, "SHQ4_sharp_q96", OAVX_FOURCC_VIDEO_TYPE_SHQ4, 96, 1920, 1080, true, false);

    printf("\n=== 2. SpeedHQ Variants (1080p Smooth Gradient @ q=96) ===\n");
    run_shq_case(ctx, "SHQ0_420", OAVX_FOURCC_VIDEO_TYPE_SHQ0, 96, 1920, 1080, false, false);
    run_shq_case(ctx, "SHQ1_420_alpha", OAVX_FOURCC_VIDEO_TYPE_SHQ1, 96, 1920, 1080, false, true);
    run_shq_case(ctx, "SHQ2_422", OAVX_FOURCC_VIDEO_TYPE_SHQ2, 96, 1920, 1080, false, false);
    run_shq_case(ctx, "SHQ3_422_alpha", OAVX_FOURCC_VIDEO_TYPE_SHQ3, 96, 1920, 1080, false, true);
    run_shq_case(ctx, "SHQ4_444", OAVX_FOURCC_VIDEO_TYPE_SHQ4, 96, 1920, 1080, false, false);
    run_shq_case(ctx, "SHQ5_444_alpha", OAVX_FOURCC_VIDEO_TYPE_SHQ5, 96, 1920, 1080, false, true);
    run_shq_case(ctx, "SHQ7_422_lumaA", OAVX_FOURCC_VIDEO_TYPE_SHQ7, 96, 1920, 1080, false, true);
    run_shq_case(ctx, "SHQ9_444_lumaA", OAVX_FOURCC_VIDEO_TYPE_SHQ9, 96, 1920, 1080, false, true);

    printf("\n=== 3. Unaligned & Odd Resolutions (SHQ0 / SHQ2 / SHQ3 / SHQ4) ===\n");
    run_shq_case(ctx, "SHQ2_854x480", OAVX_FOURCC_VIDEO_TYPE_SHQ2, 96, 854, 480, false, false);
    run_shq_case(ctx, "SHQ2_1366x768", OAVX_FOURCC_VIDEO_TYPE_SHQ2, 96, 1366, 768, false, false);
    run_shq_case(ctx, "SHQ0_1281x721", OAVX_FOURCC_VIDEO_TYPE_SHQ0, 96, 1281, 721, false, false);
    run_shq_case(ctx, "SHQ2_1281x721", OAVX_FOURCC_VIDEO_TYPE_SHQ2, 96, 1281, 721, false, false);
    run_shq_case(ctx, "SHQ3_1281x721", OAVX_FOURCC_VIDEO_TYPE_SHQ3, 96, 1281, 721, false, true);
    run_shq_case(ctx, "SHQ4_1281x721", OAVX_FOURCC_VIDEO_TYPE_SHQ4, 96, 1281, 721, false, false);

    printf("\n=== 4. 20-Frame Motion Loopback (720p @ q=96) ===\n");
    run_motion_test(ctx, OAVX_FOURCC_VIDEO_TYPE_SHQ2, "SHQ2_motion_720p");
    run_motion_test(ctx, OAVX_FOURCC_VIDEO_TYPE_SHQ3, "SHQ3_motion_720p");

    oavx_context_destroy(ctx);
    return 0;
}
