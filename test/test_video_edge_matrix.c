/*
 * SPDX-License-Identifier: AGPL-3.0-or-later WITH Classpath-exception-2.0
 * Copyright (c) 2026 Saif Mukhtar
 */

#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <math.h>
#include <time.h>
#include "openavx.h"
#include "avx_color.h"

static double psnr_u8(const uint8_t *a, const uint8_t *b, size_t n) {
    double mse = 0.0;
    for (size_t i = 0; i < n; ++i) {
        double d = (double)a[i] - (double)b[i];
        mse += d * d;
    }
    mse /= (double)n;
    return (mse == 0.0) ? 999.0 : 10.0 * log10((255.0 * 255.0) / mse);
}

static void test_av01_and_mjpeg(oavx_context_t *ctx) {
    printf("=== 1. AV01 (AV1 8-bit & 10-bit) and MJPEG Codecs ===\n");
    const struct {
        const char *label;
        oavx_fourcc_video_type_e in_fcc;
        uint32_t codec;
        oavx_color_format_e rx_fmt;
    } cases[3] = {
        {"BGRA -> AV01 -> BGRA", OAVX_FOURCC_VIDEO_TYPE_BGRA, OAVX_FOURCC_VIDEO_TYPE_AV01, OAVX_COLOR_FORMAT_BGRX_BGRA},
        {"P216 -> AV01 -> P216", OAVX_FOURCC_VIDEO_TYPE_P216, OAVX_FOURCC_VIDEO_TYPE_AV01, OAVX_COLOR_FORMAT_P216},
        {"BGRA -> MJPEG -> BGRA", OAVX_FOURCC_VIDEO_TYPE_BGRA, OAVX_FOURCC_VIDEO_TYPE_MJPEG,
         OAVX_COLOR_FORMAT_BGRX_BGRA}};

    const uint32_t w = 640, h = 360;
    for (int ci = 0; ci < 3; ++ci) {
        oavx_stream_config_t tx_cfg = {.name = cases[ci].label,
                                       .direction = OAVX_DIR_TRANSMIT,
                                       .clock_sync = false,
                                       .transport = OAVX_TRANSPORT_TCP};
        oavx_stream_t *tx = oavx_stream_open(ctx, &tx_cfg);
        oavx_stream_set_video_compression(tx, cases[ci].codec, 2000);
        const oavx_endpoint_t *ep = oavx_stream_get_endpoint(tx);

        oavx_stream_config_t rx_cfg = {.name = "EdgeRx",
                                       .endpoint = ep->address,
                                       .direction = OAVX_DIR_RECEIVE,
                                       .color_format = cases[ci].rx_fmt,
                                       .bandwidth = OAVX_BANDWIDTH_HIGHEST,
                                       .clock_sync = false,
                                       .transport = OAVX_TRANSPORT_TCP};
        oavx_stream_t *rx = oavx_stream_open(ctx, &rx_cfg);
        oavx_stream_get_connection_count(tx, 1000);

        size_t sz = (size_t)w * h * 4;
        uint8_t *buf = (uint8_t *)malloc(sz);
        for (uint32_t y = 0; y < h; ++y) {
            for (uint32_t x = 0; x < w; ++x) {
                size_t idx = ((size_t)y * w + x) * 4;
                if (cases[ci].in_fcc == OAVX_FOURCC_VIDEO_TYPE_P216) {
                    uint16_t *yp = (uint16_t *)buf;
                    uint16_t *uvp = (uint16_t *)(buf + (size_t)w * h * 2);
                    yp[y * w + x] = (uint16_t)((100 + (x * 700) / w) << 6);
                    uvp[y * w + x] = 0x8000;
                } else {
                    buf[idx + 0] = (uint8_t)((x * 255) / w);
                    buf[idx + 1] = (uint8_t)((y * 255) / h);
                    buf[idx + 2] = 180;
                    buf[idx + 3] = 255;
                }
            }
        }

        oavx_video_frame_t vf = {
            .width = w,
            .height = h,
            .fourcc = cases[ci].in_fcc,
            .scan_type = OAVX_SCAN_PROGRESSIVE,
            .planes = {buf, (cases[ci].in_fcc == OAVX_FOURCC_VIDEO_TYPE_P216) ? (buf + (size_t)w * h * 2) : NULL},
            .strides = {(cases[ci].in_fcc == OAVX_FOURCC_VIDEO_TYPE_P216) ? w * 2 : w * 4,
                        (cases[ci].in_fcc == OAVX_FOURCC_VIDEO_TYPE_P216) ? w * 2 : 0},
            .framerate = {30, 1}};

        bool got = false;
        uint32_t out_fcc = 0;
        for (int f = 0; f < 10 && !got; ++f) {
            vf.pts_ns = (uint64_t)(f + 1) * 33333333ULL;
            oavx_stream_send_video(tx, &vf);
            oavx_video_frame_t out;
            memset(&out, 0, sizeof(out));
            if (oavx_stream_receive(rx, &out, NULL, NULL, 300) == OAVX_FRAME_TYPE_VIDEO) {
                got = true;
                out_fcc = out.fourcc;
                oavx_stream_release_video(rx, &out);
            }
        }
        printf("  %-24s | got=%d out_fourcc=0x%08X (%.4s)\n", cases[ci].label, got, out_fcc,
               got ? (const char *)&out_fcc : "NONE");

        free(buf);
        oavx_stream_close(rx);
        oavx_stream_close(tx);
    }
}

static void test_color_formats_and_rgb_order(oavx_context_t *ctx) {
    printf("\n=== 2. Untested Pixel Formats (UYVA, YV12, RGBA, RGBX, BGRX) ===\n");
    const uint32_t w = 640, h = 360;

    /* 2a. Pure Red pixel (R=220, G=20, B=30, A=128) through RGBA/RGBX/BGRX -> H264/SHQ2 -> BGRA */
    const struct {
        const char *label;
        oavx_fourcc_video_type_e in_fcc;
        uint32_t codec;
    } rgb_cases[4] = {{"RGBA -> H264 -> BGRA", OAVX_FOURCC_VIDEO_TYPE_RGBA, OAVX_FOURCC_VIDEO_TYPE_H264},
                      {"RGBX -> H264 -> BGRA", OAVX_FOURCC_VIDEO_TYPE_RGBX, OAVX_FOURCC_VIDEO_TYPE_H264},
                      {"RGBA -> SHQ2 -> BGRA", OAVX_FOURCC_VIDEO_TYPE_RGBA, OAVX_FOURCC_VIDEO_TYPE_SHQ2},
                      {"BGRX -> SHQ2 -> BGRA", OAVX_FOURCC_VIDEO_TYPE_BGRX, OAVX_FOURCC_VIDEO_TYPE_SHQ2}};

    for (int ci = 0; ci < 4; ++ci) {
        oavx_stream_config_t tx_cfg = {
            .name = rgb_cases[ci].label, .direction = OAVX_DIR_TRANSMIT, .transport = OAVX_TRANSPORT_TCP};
        oavx_stream_t *tx = oavx_stream_open(ctx, &tx_cfg);
        oavx_stream_set_video_compression(tx, rgb_cases[ci].codec, 4000);
        const oavx_endpoint_t *ep = oavx_stream_get_endpoint(tx);

        oavx_stream_config_t rx_cfg = {.name = "RgbRx",
                                       .endpoint = ep->address,
                                       .direction = OAVX_DIR_RECEIVE,
                                       .color_format = OAVX_COLOR_FORMAT_BGRX_BGRA,
                                       .bandwidth = OAVX_BANDWIDTH_HIGHEST,
                                       .transport = OAVX_TRANSPORT_TCP};
        oavx_stream_t *rx = oavx_stream_open(ctx, &rx_cfg);
        oavx_stream_get_connection_count(tx, 1000);

        uint8_t *buf = (uint8_t *)malloc((size_t)w * h * 4);
        bool is_rgba_order = (rgb_cases[ci].in_fcc == OAVX_FOURCC_VIDEO_TYPE_RGBA ||
                              rgb_cases[ci].in_fcc == OAVX_FOURCC_VIDEO_TYPE_RGBX);
        for (size_t i = 0; i < (size_t)w * h; ++i) {
            if (is_rgba_order) {
                buf[i * 4 + 0] = 220;
                buf[i * 4 + 1] = 20;
                buf[i * 4 + 2] = 30;
                buf[i * 4 + 3] = 128; /* R=220,G=20,B=30 */
            } else {
                buf[i * 4 + 0] = 30;
                buf[i * 4 + 1] = 20;
                buf[i * 4 + 2] = 220;
                buf[i * 4 + 3] = 128; /* B=30,G=20,R=220 */
            }
        }
        oavx_video_frame_t vf = {.width = w,
                                 .height = h,
                                 .fourcc = rgb_cases[ci].in_fcc,
                                 .scan_type = OAVX_SCAN_PROGRESSIVE,
                                 .planes = {buf},
                                 .strides = {w * 4},
                                 .framerate = {30, 1},
                                 .pts_ns = 1000000ULL};
        oavx_stream_send_video(tx, &vf);
        oavx_video_frame_t out;
        memset(&out, 0, sizeof(out));
        bool got = (oavx_stream_receive(rx, &out, NULL, NULL, 500) == OAVX_FRAME_TYPE_VIDEO);
        uint8_t b = 0, g = 0, r = 0;
        if (got && out.planes[0]) {
            size_t mid = ((size_t)(h / 2) * out.strides[0]) + (w / 2) * 4;
            b = out.planes[0][mid + 0];
            g = out.planes[0][mid + 1];
            r = out.planes[0][mid + 2];
            oavx_stream_release_video(rx, &out);
        }
        printf("  %-24s | got=%d | center_RGB=(%3u,%3u,%3u) expected=(220, 20, 30) | %s\n", rgb_cases[ci].label, got, r,
               g, b, (r > 190 && b < 60) ? "OK" : "CHANNEL_SWAP!");

        free(buf);
        oavx_stream_close(rx);
        oavx_stream_close(tx);
    }

    /* 2b. UYVA & YV12 avx_color roundtrips */
    uint8_t *rgba_ref = (uint8_t *)malloc((size_t)w * h * 4);
    uint8_t *rgba_out = (uint8_t *)malloc((size_t)w * h * 4);
    uint8_t *uyvy = (uint8_t *)malloc((size_t)w * h * 2);
    uint8_t *alpha = (uint8_t *)malloc((size_t)w * h);
    for (uint32_t y = 0; y < h; ++y) {
        for (uint32_t x = 0; x < w; ++x) {
            size_t i = ((size_t)y * w + x) * 4;
            rgba_ref[i + 0] = 220;
            rgba_ref[i + 1] = (uint8_t)((y * 200) / h);
            rgba_ref[i + 2] = 30;
            rgba_ref[i + 3] = (uint8_t)((x * 255) / (w - 1));
        }
    }
    avx_color_rgba_to_uyva(rgba_ref, uyvy, alpha, (int)w, (int)h);
    avx_color_uyva_to_rgba(uyvy, alpha, rgba_out, (int)w, (int)h);
    printf("  %-24s | PSNR=%.2f dB | center_RGB=(%3u,%3u,%3u) A=%u\n", "RGBA -> UYVA -> RGBA",
           psnr_u8(rgba_ref, rgba_out, (size_t)w * h * 4), rgba_out[(h / 2 * w + w / 2) * 4 + 0],
           rgba_out[(h / 2 * w + w / 2) * 4 + 1], rgba_out[(h / 2 * w + w / 2) * 4 + 2],
           rgba_out[(h / 2 * w + w / 2) * 4 + 3]);

    uint8_t *yv_y = (uint8_t *)malloc((size_t)w * h);
    uint8_t *yv_u = (uint8_t *)malloc((size_t)w * h / 4);
    uint8_t *yv_v = (uint8_t *)malloc((size_t)w * h / 4);
    avx_color_rgba_to_yv12(rgba_ref, w * 4, yv_y, w, yv_v, w / 2, yv_u, w / 2, (int)w, (int)h);
    avx_color_yv12_to_rgba(yv_y, w, yv_v, w / 2, yv_u, w / 2, rgba_out, w * 4, (int)w, (int)h);
    size_t mid = ((size_t)(h / 2) * w + (w / 2)) * 4;
    printf("  %-24s | center_RGB=(%3u,%3u,%3u) expected_R>190,B<60 | %s\n", "RGBA -> YV12 -> RGBA", rgba_out[mid + 0],
           rgba_out[mid + 1], rgba_out[mid + 2],
           (rgba_out[mid + 0] > 190 && rgba_out[mid + 2] < 60) ? "OK" : "UV_SWAP!");

    free(rgba_ref);
    free(rgba_out);
    free(uyvy);
    free(alpha);
    free(yv_y);
    free(yv_u);
    free(yv_v);
}

static void test_padded_strides_and_odd_dims(oavx_context_t *ctx) {
    printf("\n=== 3. Padded Strides & Odd Dimensions (1281x721) ===\n");
    /* 3a. Padded stride (1280x720 BGRA with 512 bytes extra padding per row = 5632 stride) */
    const uint32_t w = 1280, h = 720, stride = 1280 * 4 + 512;
    const uint32_t codecs[3] = {0, OAVX_FOURCC_VIDEO_TYPE_SHQ2, OAVX_FOURCC_VIDEO_TYPE_H264};
    const char *names[3] = {"PaddedStride_RAW", "PaddedStride_SHQ2", "PaddedStride_H264"};

    uint8_t *bgra = (uint8_t *)malloc((size_t)h * stride);
    for (uint32_t y = 0; y < h; ++y) {
        uint8_t *row = bgra + (size_t)y * stride;
        for (uint32_t x = 0; x < w; ++x) {
            row[x * 4 + 0] = (uint8_t)(x & 0xFF);
            row[x * 4 + 1] = (uint8_t)(y & 0xFF);
            row[x * 4 + 2] = 160;
            row[x * 4 + 3] = 255;
        }
        /* Fill stride padding with canary 0xDE */
        memset(row + (size_t)w * 4, 0xDE, stride - (size_t)w * 4);
    }

    for (int ci = 0; ci < 3; ++ci) {
        oavx_stream_config_t tx_cfg = {
            .name = names[ci], .direction = OAVX_DIR_TRANSMIT, .transport = OAVX_TRANSPORT_TCP};
        oavx_stream_t *tx = oavx_stream_open(ctx, &tx_cfg);
        if (codecs[ci]) oavx_stream_set_video_compression(tx, codecs[ci], 6000);
        const oavx_endpoint_t *ep = oavx_stream_get_endpoint(tx);

        oavx_stream_config_t rx_cfg = {.name = "StrRx",
                                       .endpoint = ep->address,
                                       .direction = OAVX_DIR_RECEIVE,
                                       .color_format = OAVX_COLOR_FORMAT_BGRX_BGRA,
                                       .bandwidth = OAVX_BANDWIDTH_HIGHEST,
                                       .transport = OAVX_TRANSPORT_TCP};
        oavx_stream_t *rx = oavx_stream_open(ctx, &rx_cfg);
        oavx_stream_get_connection_count(tx, 1000);

        oavx_video_frame_t vf = {.width = w,
                                 .height = h,
                                 .fourcc = OAVX_FOURCC_VIDEO_TYPE_BGRA,
                                 .scan_type = OAVX_SCAN_PROGRESSIVE,
                                 .planes = {bgra},
                                 .strides = {stride},
                                 .framerate = {30, 1},
                                 .pts_ns = 1000000ULL};
        oavx_stream_send_video(tx, &vf);
        oavx_video_frame_t out;
        memset(&out, 0, sizeof(out));
        bool got = (oavx_stream_receive(rx, &out, NULL, NULL, 500) == OAVX_FRAME_TYPE_VIDEO);
        int max_err = 0;
        if (got && out.planes[0]) {
            /* Check row 500 pixel 100 (should NOT be sheared by padding!) */
            const uint8_t *r500 = out.planes[0] + 500 * out.strides[0];
            int eb = abs((int)r500[100 * 4 + 0] - (100 & 0xFF));
            int eg = abs((int)r500[100 * 4 + 1] - (500 & 0xFF));
            int er = abs((int)r500[100 * 4 + 2] - 160);
            max_err = eb > eg ? eb : eg;
            if (er > max_err) max_err = er;
            oavx_stream_release_video(rx, &out);
        }
        printf("  %-24s | got=%d | row500_px100_max_err=%d (%s)\n", names[ci], got, max_err,
               (got && max_err < 12) ? "NO_SHEAR" : "SHEARED/FAIL");

        oavx_stream_close(rx);
        oavx_stream_close(tx);
    }
    free(bgra);

    /* 3b. Odd dimensions (1281x721) across H264 / HEVC / RAW under ASan */
    const uint32_t ow = 1281, oh = 721;
    uint8_t *obuf = (uint8_t *)calloc((size_t)ow * oh * 4, 1);
    const uint32_t ocodecs[3] = {0, OAVX_FOURCC_VIDEO_TYPE_H264, OAVX_FOURCC_VIDEO_TYPE_HEVC};
    const char *onames[3] = {"Odd_1281x721_RAW", "Odd_1281x721_H264", "Odd_1281x721_HEVC"};
    for (int ci = 0; ci < 3; ++ci) {
        oavx_stream_config_t tx_cfg = {
            .name = onames[ci], .direction = OAVX_DIR_TRANSMIT, .transport = OAVX_TRANSPORT_TCP};
        oavx_stream_t *tx = oavx_stream_open(ctx, &tx_cfg);
        if (ocodecs[ci]) oavx_stream_set_video_compression(tx, ocodecs[ci], 4000);
        const oavx_endpoint_t *ep = oavx_stream_get_endpoint(tx);

        oavx_stream_config_t rx_cfg = {.name = "OddRx",
                                       .endpoint = ep->address,
                                       .direction = OAVX_DIR_RECEIVE,
                                       .color_format = OAVX_COLOR_FORMAT_BGRX_BGRA,
                                       .bandwidth = OAVX_BANDWIDTH_HIGHEST,
                                       .transport = OAVX_TRANSPORT_TCP};
        oavx_stream_t *rx = oavx_stream_open(ctx, &rx_cfg);
        oavx_stream_get_connection_count(tx, 1000);

        oavx_video_frame_t vf = {.width = ow,
                                 .height = oh,
                                 .fourcc = OAVX_FOURCC_VIDEO_TYPE_BGRA,
                                 .scan_type = OAVX_SCAN_PROGRESSIVE,
                                 .planes = {obuf},
                                 .strides = {ow * 4},
                                 .framerate = {30, 1},
                                 .pts_ns = 1000000ULL};
        oavx_stream_send_video(tx, &vf);
        oavx_video_frame_t out;
        memset(&out, 0, sizeof(out));
        bool got = (oavx_stream_receive(rx, &out, NULL, NULL, 500) == OAVX_FRAME_TYPE_VIDEO);
        printf("  %-24s | got=%d out=%ux%u\n", onames[ci], got, out.width, out.height);
        if (got) oavx_stream_release_video(rx, &out);

        oavx_stream_close(rx);
        oavx_stream_close(tx);
    }
    free(obuf);
}

int main(void) {
    oavx_context_t *ctx = oavx_context_create();
    if (!ctx) return 1;

    test_av01_and_mjpeg(ctx);
    test_color_formats_and_rgb_order(ctx);
    test_padded_strides_and_odd_dims(ctx);

    oavx_context_destroy(ctx);
    return 0;
}
