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
#include "openavx.h"
#include "avx_platform.h"
#include "avx_hdr.h"
#include "avx_color.h"

static void sleep_ms(int ms) {
    avx_sleep_ms((uint32_t)ms);
}

static size_t v210_stride_bytes(uint32_t width) {
    /* SMPTE 292M V210 packs 48 pixels into 128-byte aligned lines */
    return (size_t)((width + 47) / 48) * 128;
}

static void pack_v210_sample_word(uint32_t *w, uint16_t a, uint16_t b, uint16_t c) {
    *w = ((uint32_t)(a & 0x3FF)) | ((uint32_t)(b & 0x3FF) << 10) | ((uint32_t)(c & 0x3FF) << 20);
}

static void unpack_v210_sample_word(uint32_t w, uint16_t *a, uint16_t *b, uint16_t *c) {
    *a = (uint16_t)(w & 0x3FF);
    *b = (uint16_t)((w >> 10) & 0x3FF);
    *c = (uint16_t)((w >> 20) & 0x3FF);
}

static void test_v210_p216_roundtrip(void) {
    printf("=== 1. V210 <-> P216 10-bit Utility Roundtrip ===\n");
    const uint32_t widths[2] = {1920, 640}; /* multiple of 6 (1920) and non-multiple of 6 (640) */
    const uint32_t height = 64;

    for (int wi = 0; wi < 2; ++wi) {
        uint32_t w = widths[wi];
        size_t v_stride = v210_stride_bytes(w);
        size_t p_y_stride = (size_t)w * 2;
        size_t p_uv_stride = (size_t)w * 2; /* 4:2:2 interleaved U,V 16-bit = w*2 bytes */

        uint8_t *v210_in = (uint8_t *)calloc(height, v_stride);
        uint8_t *v210_out = (uint8_t *)calloc(height, v_stride);
        uint16_t *p216_y = (uint16_t *)calloc((size_t)height * w, sizeof(uint16_t));
        uint16_t *p216_uv = (uint16_t *)calloc((size_t)height * w, sizeof(uint16_t));

        /* Fill V210 with full 0..1023 10-bit ramp (including lower 2 bits) */
        for (uint32_t y = 0; y < height; ++y) {
            uint32_t *row = (uint32_t *)(v210_in + y * v_stride);
            uint32_t blocks = (w + 5) / 6;
            for (uint32_t b = 0; b < blocks; ++b) {
                uint32_t base = b * 6 + y * 13;
                uint16_t u0 = (uint16_t)((base + 0) & 0x3FF);
                uint16_t y0 = (uint16_t)((base + 1) & 0x3FF);
                uint16_t v0 = (uint16_t)((base + 2) & 0x3FF);
                uint16_t y1 = (uint16_t)((base + 3) & 0x3FF);
                uint16_t u2 = (uint16_t)((base + 4) & 0x3FF);
                uint16_t y2 = (uint16_t)((base + 5) & 0x3FF);
                uint16_t v2 = (uint16_t)((base + 6) & 0x3FF);
                uint16_t y3 = (uint16_t)((base + 7) & 0x3FF);
                uint16_t u4 = (uint16_t)((base + 8) & 0x3FF);
                uint16_t y4 = (uint16_t)((base + 9) & 0x3FF);
                uint16_t v4 = (uint16_t)((base + 10) & 0x3FF);
                uint16_t y5 = (uint16_t)((base + 11) & 0x3FF);
                pack_v210_sample_word(&row[b * 4 + 0], u0, y0, v0);
                pack_v210_sample_word(&row[b * 4 + 1], y1, u2, y2);
                pack_v210_sample_word(&row[b * 4 + 2], v2, y3, u4);
                pack_v210_sample_word(&row[b * 4 + 3], y4, v4, y5);
            }
        }

        oavx_video_frame_t f_v210_in = {.width = w, .height = height, .planes = {v210_in}, .strides = {v_stride}};
        oavx_video_frame_t f_p216 = {.width = w,
                                     .height = height,
                                     .fourcc = OAVX_FOURCC_VIDEO_TYPE_P216,
                                     .planes = {(uint8_t *)p216_y, (uint8_t *)p216_uv},
                                     .strides = {p_y_stride, p_uv_stride}};
        oavx_video_frame_t f_v210_out = {.width = w, .height = height, .planes = {v210_out}, .strides = {v_stride}};

        oavx_util_V210_to_P216(&f_v210_in, &f_p216);
        oavx_util_P216_to_V210(&f_p216, &f_v210_out);

        /* Compare active pixel samples (ignore trailing padding past w in non-mod-6 rows) */
        int mismatches = 0;
        int max_err = 0;
        int lsb_nonzero = 0;
        for (uint32_t y = 0; y < height; ++y) {
            const uint32_t *ri = (const uint32_t *)(v210_in + y * v_stride);
            const uint32_t *ro = (const uint32_t *)(v210_out + y * v_stride);
            uint32_t full_blocks = (w + 5) / 6;
            for (uint32_t b = 0; b < full_blocks; ++b) {
                uint32_t base_x = b * 6;
                uint16_t a1[12], a2[12];
                for (int k = 0; k < 4; ++k) {
                    unpack_v210_sample_word(ri[b * 4 + k], &a1[k * 3 + 0], &a1[k * 3 + 1], &a1[k * 3 + 2]);
                    unpack_v210_sample_word(ro[b * 4 + k], &a2[k * 3 + 0], &a2[k * 3 + 1], &a2[k * 3 + 2]);
                }
                /* Active samples in V210 6-pixel block: 2 samples per pixel (luma + 1 chroma) */
                uint32_t rem_px = (w - base_x >= 6) ? 6 : (w - base_x);
                uint32_t active_samples = rem_px * 2;
                for (uint32_t s = 0; s < active_samples; ++s) {
                    if (a1[s] != a2[s]) {
                        mismatches++;
                        int e = abs((int)a1[s] - (int)a2[s]);
                        if (e > max_err) max_err = e;
                    }
                    if ((a2[s] & 3) != 0) lsb_nonzero++;
                }
            }
        }
        /* Also check whether P216 has non-zero lower 8 bits */
        int p216_lsb = 0;
        for (uint32_t i = 0; i < w * height; ++i) {
            if ((p216_y[i] & 0xFF) != 0) p216_lsb++;
        }

        printf("  w=%4u h=%2u | mismatches=%d max_10bit_err=%d | v210_lsb_words=%d | p216_lsb_pixels=%d\n", w, height,
               mismatches, max_err, lsb_nonzero, p216_lsb);

        free(v210_in);
        free(v210_out);
        free(p216_y);
        free(p216_uv);
    }
}

static void test_p216_pa16_loopback_and_color(oavx_context_t *ctx) {
    printf("\n=== 2. 1080p P216 & PA16 Loopback + Color Precision ===\n");
    const uint32_t w = 1920, h = 1080;
    const size_t plane_bytes = (size_t)w * h * 2;

    uint16_t *y_in = (uint16_t *)malloc(plane_bytes);
    uint16_t *uv_in = (uint16_t *)malloc(plane_bytes);
    uint16_t *a_in = (uint16_t *)malloc(plane_bytes);
    for (uint32_t y = 0; y < h; ++y) {
        for (uint32_t x = 0; x < w; ++x) {
            uint32_t idx = y * w + x;
            y_in[idx] = (uint16_t)((x * 34 + y * 7) & 0xFFFF);
            uv_in[idx] = (uint16_t)(((x & 1) ? 0x8040 : 0x7FC0) + (y & 0x3F));
            a_in[idx] = (uint16_t)((x * 65535U) / (w - 1));
        }
    }

    const struct {
        const char *label;
        oavx_fourcc_video_type_e fourcc;
        oavx_transport_e transport;
        const char *passphrase;
    } cases[5] = {{"TCP_1080P_P216", OAVX_FOURCC_VIDEO_TYPE_P216, OAVX_TRANSPORT_TCP, NULL},
                  {"RUDP_1080P_P216", OAVX_FOURCC_VIDEO_TYPE_P216, OAVX_TRANSPORT_RUDP, NULL},
                  {"RUDP_E2EE_1080P_P216", OAVX_FOURCC_VIDEO_TYPE_P216, OAVX_TRANSPORT_RUDP, "hdr-p216-key"},
                  {"TCP_1080P_PA16_ALPHA", OAVX_FOURCC_VIDEO_TYPE_PA16, OAVX_TRANSPORT_TCP, NULL},
                  {"RUDP_E2EE_1080P_PA16", OAVX_FOURCC_VIDEO_TYPE_PA16, OAVX_TRANSPORT_RUDP, "hdr-pa16-key"}};

    for (int ci = 0; ci < 5; ++ci) {
        oavx_stream_config_t tx_cfg = {.name = cases[ci].label,
                                       .direction = OAVX_DIR_TRANSMIT,
                                       .clock_sync = false,
                                       .transport = cases[ci].transport,
                                       .passphrase = cases[ci].passphrase};
        oavx_stream_t *tx = oavx_stream_open(ctx, &tx_cfg);
        const oavx_endpoint_t *ep = oavx_stream_get_endpoint(tx);
        oavx_stream_config_t rx_cfg = {.name = "HdrRx",
                                       .endpoint = ep->address,
                                       .direction = OAVX_DIR_RECEIVE,
                                       .color_format = OAVX_COLOR_FORMAT_FASTEST,
                                       .bandwidth = OAVX_BANDWIDTH_HIGHEST,
                                       .clock_sync = false,
                                       .transport = cases[ci].transport,
                                       .passphrase = cases[ci].passphrase};
        oavx_stream_t *rx = oavx_stream_open(ctx, &rx_cfg);
        oavx_stream_get_connection_count(tx, 1000);

        bool has_alpha = (cases[ci].fourcc == OAVX_FOURCC_VIDEO_TYPE_PA16);
        oavx_video_frame_t vf_in = {
            .width = w,
            .height = h,
            .fourcc = cases[ci].fourcc,
            .scan_type = OAVX_SCAN_PROGRESSIVE,
            .planes = {(uint8_t *)y_in, (uint8_t *)uv_in, has_alpha ? (uint8_t *)a_in : NULL, NULL},
            .strides = {w * 2, w * 2, has_alpha ? w * 2 : 0, 0},
            .framerate = {60, 1},
            .pts_ns = 123456789ULL};

        bool got = false;
        int y_err = -1, uv_err = -1, a_err = 0;
        uint32_t out_fourcc = 0;
        for (int attempt = 0; attempt < 5 && !got; ++attempt) {
            oavx_stream_send_video(tx, &vf_in);
            oavx_video_frame_t vf_out;
            memset(&vf_out, 0, sizeof(vf_out));
            if (oavx_stream_receive(rx, &vf_out, NULL, NULL, 500) == OAVX_FRAME_TYPE_VIDEO) {
                out_fourcc = vf_out.fourcc;
                y_err = (vf_out.planes[0] && memcmp(vf_out.planes[0], y_in, plane_bytes) == 0) ? 0 : 1;
                uv_err = (vf_out.planes[1] && memcmp(vf_out.planes[1], uv_in, plane_bytes) == 0) ? 0 : 1;
                if (has_alpha) {
                    a_err = (vf_out.planes[2] && memcmp(vf_out.planes[2], a_in, plane_bytes) == 0) ? 0 : 1;
                }
                got = true;
                oavx_stream_release_video(rx, &vf_out);
            }
        }
        printf("  %-22s | got=%d fourcc=0x%08X | y_exact=%s uv_exact=%s a_exact=%s\n", cases[ci].label, got, out_fourcc,
               y_err == 0 ? "YES" : "NO", uv_err == 0 ? "YES" : "NO", has_alpha ? (a_err == 0 ? "YES" : "NO") : "N/A");

        oavx_stream_close(rx);
        oavx_stream_close(tx);
    }

    /* Check avx_color_p216_to_rgba & avx_color_uyvy_to_p216 (contiguous Y+UV buffer) */
    uint8_t *p216_contig = (uint8_t *)malloc(plane_bytes * 2);
    memcpy(p216_contig, y_in, plane_bytes);
    memcpy(p216_contig + plane_bytes, uv_in, plane_bytes);
    uint8_t *uyvy = (uint8_t *)malloc((size_t)w * h * 2);
    uint8_t *rgba = (uint8_t *)malloc((size_t)w * h * 4);
    uint16_t *p216_back = (uint16_t *)malloc(plane_bytes * 2);
    avx_color_p216_to_uyvy(p216_contig, uyvy, (int)w, (int)h);
    avx_color_uyvy_to_p216(uyvy, (uint8_t *)p216_back, (int)w, (int)h);
    avx_color_p216_to_rgba(p216_contig, rgba, (int)w, (int)h);
    free(p216_contig);
    int non_zero_rgba = 0;
    for (size_t i = 0; i < (size_t)w * h * 4; i += 64) {
        if (rgba[i] != 0) non_zero_rgba++;
    }
    printf("  avx_color_p216_to_rgba | sampled_nonzero=%d (non-crashing 1080p)\n", non_zero_rgba);

    free(uyvy);
    free(rgba);
    free(p216_back);
    free(y_in);
    free(uv_in);
    free(a_in);
}

static void test_p216_compressed_codecs(oavx_context_t *ctx) {
    printf("\n=== 3. P216 Over Compressed Codecs (HEVC / H264) ===\n");
    const uint32_t w = 1280, h = 720;
    const size_t plane_bytes = (size_t)w * h * 2;
    uint16_t *y_in = (uint16_t *)malloc(plane_bytes);
    uint16_t *uv_in = (uint16_t *)malloc(plane_bytes);

    /* Smooth 10-bit ramp (shifted to 16-bit MSBs) to check if 10-bit precision survives */
    for (uint32_t y = 0; y < h; ++y) {
        for (uint32_t x = 0; x < w; ++x) {
            uint16_t val10 = (uint16_t)(64 + ((x * 876) / (w - 1))); /* 64..940 */
            y_in[y * w + x] = (uint16_t)(val10 << 6);
            uv_in[y * w + x] = 0x8000;
        }
    }

    const struct {
        const char *label;
        uint32_t codec;
    } codecs[2] = {{"P216 -> HEVC", OAVX_FOURCC_VIDEO_TYPE_HEVC}, {"P216 -> H264", OAVX_FOURCC_VIDEO_TYPE_H264}};

    for (int ci = 0; ci < 2; ++ci) {
        oavx_stream_config_t tx_cfg = {.name = codecs[ci].label,
                                       .direction = OAVX_DIR_TRANSMIT,
                                       .clock_sync = false,
                                       .transport = OAVX_TRANSPORT_TCP};
        oavx_stream_t *tx = oavx_stream_open(ctx, &tx_cfg);
        oavx_stream_set_video_compression(tx, codecs[ci].codec, 15000);
        const oavx_endpoint_t *ep = oavx_stream_get_endpoint(tx);
        oavx_stream_config_t rx_cfg = {.name = "CompHdrRx",
                                       .endpoint = ep->address,
                                       .direction = OAVX_DIR_RECEIVE,
                                       .color_format = OAVX_COLOR_FORMAT_P216,
                                       .bandwidth = OAVX_BANDWIDTH_HIGHEST,
                                       .clock_sync = false,
                                       .transport = OAVX_TRANSPORT_TCP};
        oavx_stream_t *rx = oavx_stream_open(ctx, &rx_cfg);
        oavx_stream_get_connection_count(tx, 1000);

        oavx_video_frame_t vf_in = {.width = w,
                                    .height = h,
                                    .fourcc = OAVX_FOURCC_VIDEO_TYPE_P216,
                                    .scan_type = OAVX_SCAN_PROGRESSIVE,
                                    .planes = {(uint8_t *)y_in, (uint8_t *)uv_in},
                                    .strides = {w * 2, w * 2},
                                    .framerate = {30, 1},
                                    .pts_ns = 1000000ULL};

        bool got = false;
        uint32_t out_fourcc = 0;
        int unique_y_levels = 0;
        uint8_t seen_8bit[256] = {0};
        uint16_t seen_10bit[1024] = {0};

        for (int f = 0; f < 10 && !got; ++f) {
            vf_in.pts_ns = (uint64_t)(f + 1) * 33333333ULL;
            oavx_stream_send_video(tx, &vf_in);
            oavx_video_frame_t vf_out;
            memset(&vf_out, 0, sizeof(vf_out));
            if (oavx_stream_receive(rx, &vf_out, NULL, NULL, 200) == OAVX_FRAME_TYPE_VIDEO) {
                out_fourcc = vf_out.fourcc;
                if (out_fourcc == OAVX_FOURCC_VIDEO_TYPE_P216 && vf_out.planes[0]) {
                    const uint16_t *yo = (const uint16_t *)vf_out.planes[0];
                    for (uint32_t x = 0; x < w; ++x)
                        seen_10bit[(yo[x] >> 6) & 0x3FF] = 1;
                    for (int k = 0; k < 1024; ++k)
                        unique_y_levels += seen_10bit[k];
                } else if (out_fourcc == OAVX_FOURCC_VIDEO_TYPE_UYVY && vf_out.planes[0]) {
                    const uint8_t *u = vf_out.planes[0];
                    for (uint32_t x = 0; x < w; ++x)
                        seen_8bit[u[x * 2 + 1]] = 1;
                    for (int k = 0; k < 256; ++k)
                        unique_y_levels += seen_8bit[k];
                }
                got = true;
                oavx_stream_release_video(rx, &vf_out);
            }
        }
        printf("  %-14s | got=%d out_fourcc=0x%08X (%.4s) | unique_Y_levels=%d\n", codecs[ci].label, got, out_fourcc,
               (const char *)&out_fourcc, unique_y_levels);

        oavx_stream_close(rx);
        oavx_stream_close(tx);
    }

    free(y_in);
    free(uv_in);
}

static void test_hdr_metadata_and_parser(oavx_context_t *ctx) {
    printf("\n=== 4. HDR Metadata Roundtrip & Parser Edge Cases ===\n");

    /* Parser edge cases */
    avx_color_info_t info;
    bool ok1 = avx_hdr_parse_color_info(
        "<color_info transfer='smpte2084' matrix=bt2020 primaries=p3 max_cll=4000 max_fall=1000/>", &info);
    printf("  parser aliases/unquoted | ok=%d pq=%d bt2020_mat=%d p3=%d cll=%u fall=%u\n", ok1,
           info.transfer == AVX_COLOR_TRANSFER_BT2100_PQ, info.matrix == AVX_COLOR_MATRIX_BT2020,
           info.primaries == AVX_COLOR_PRIMARIES_DCI_P3, info.max_cll, info.max_fall);

    char small_buf[24];
    bool ok_small = avx_hdr_format_color_info(&info, small_buf, sizeof(small_buf));
    bool ok_bad = avx_hdr_parse_color_info("<unrelated tag=\"1\"/>", &info);
    printf("  parser bounds/invalid   | small_buf_rejected=%d bad_tag_rejected=%d\n", !ok_small, !ok_bad);

    /* Live loopback + framesync metadata preservation */
    avx_color_info_t tx_hdr = {.transfer = AVX_COLOR_TRANSFER_BT2100_PQ,
                               .matrix = AVX_COLOR_MATRIX_BT2020,
                               .primaries = AVX_COLOR_PRIMARIES_BT2020,
                               .max_cll = 1000,
                               .max_fall = 400};
    char xml[256];
    avx_hdr_format_color_info(&tx_hdr, xml, sizeof(xml));

    const uint32_t w = 320, h = 240;
    uint8_t *buf = (uint8_t *)calloc((size_t)w * h * 4, 1);

    oavx_stream_config_t tx_cfg = {
        .name = "HdrMetaTx", .direction = OAVX_DIR_TRANSMIT, .clock_sync = false, .transport = OAVX_TRANSPORT_TCP};
    oavx_stream_t *tx = oavx_stream_open(ctx, &tx_cfg);
    const oavx_endpoint_t *ep = oavx_stream_get_endpoint(tx);
    oavx_stream_config_t rx_cfg = {.name = "HdrMetaRx",
                                   .endpoint = ep->address,
                                   .direction = OAVX_DIR_RECEIVE,
                                   .color_format = OAVX_COLOR_FORMAT_FASTEST,
                                   .bandwidth = OAVX_BANDWIDTH_HIGHEST,
                                   .clock_sync = false,
                                   .transport = OAVX_TRANSPORT_TCP};
    oavx_stream_t *rx = oavx_stream_open(ctx, &rx_cfg);
    oavx_stream_get_connection_count(tx, 1000);
    oavx_framesync_t *fs = oavx_framesync_create(rx);

    oavx_video_frame_t vf_in = {.width = w,
                                .height = h,
                                .fourcc = OAVX_FOURCC_VIDEO_TYPE_P216,
                                .scan_type = OAVX_SCAN_PROGRESSIVE,
                                .planes = {buf, buf},
                                .strides = {w * 2, w * 2},
                                .framerate = {60, 1},
                                .pts_ns = 999999ULL};
    avx_hdr_frame_set_color_info(&vf_in, &tx_hdr, xml, sizeof(xml));

    bool fs_got = false, hdr_ok = false;
    avx_color_info_t rx_hdr = {0};
    for (int i = 0; i < 6 && !fs_got; ++i) {
        oavx_stream_send_video(tx, &vf_in);
        sleep_ms(20);
        oavx_video_frame_t fs_out;
        memset(&fs_out, 0, sizeof(fs_out));
        oavx_framesync_capture_video(fs, &fs_out, OAVX_SCAN_PROGRESSIVE);
        if (fs_out.width == w && fs_out.metadata) {
            fs_got = true;
            hdr_ok = avx_hdr_frame_get_color_info(&fs_out, &rx_hdr);
        }
        oavx_framesync_free_video(fs, &fs_out);
    }
    printf("  framesync HDR E2EE      | got=%d parsed=%d is_hdr=%d cll=%u fall=%u\n", fs_got, hdr_ok,
           avx_hdr_is_hdr(&rx_hdr), rx_hdr.max_cll, rx_hdr.max_fall);

    oavx_framesync_destroy(fs);
    oavx_stream_close(rx);
    oavx_stream_close(tx);
    free(buf);
}

int main(void) {
    oavx_context_t *ctx = oavx_context_create();
    if (!ctx) return 1;

    test_v210_p216_roundtrip();
    test_p216_pa16_loopback_and_color(ctx);
    test_p216_compressed_codecs(ctx);
    test_hdr_metadata_and_parser(ctx);

    oavx_context_destroy(ctx);
    return 0;
}
