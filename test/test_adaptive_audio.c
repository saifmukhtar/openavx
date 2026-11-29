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
#include "avx_audio_codec.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static void sleep_ms(long ms) {
    avx_sleep_ms((uint32_t)ms);
}

static void check_tone_separation(const float *l, const float *r, uint32_t frames, const char *label) {
    float c440_l = 0, s440_l = 0, c1k_l = 0, s1k_l = 0;
    float c440_r = 0, s440_r = 0, c1k_r = 0, s1k_r = 0;
    for (uint32_t i = 0; i < frames; ++i) {
        if (!isfinite(l[i]) || !isfinite(r[i])) {
            fprintf(stderr, "[FAIL] %s: non-finite sample at %u\n", label, i);
            exit(1);
        }
        float p440 = 2.0f * (float)M_PI * 440.0f * (float)i / 48000.0f;
        float p1k = 2.0f * (float)M_PI * 1000.0f * (float)i / 48000.0f;
        c440_l += l[i] * cosf(p440);
        s440_l += l[i] * sinf(p440);
        c1k_l += l[i] * cosf(p1k);
        s1k_l += l[i] * sinf(p1k);
        c440_r += r[i] * cosf(p440);
        s440_r += r[i] * sinf(p440);
        c1k_r += r[i] * cosf(p1k);
        s1k_r += r[i] * sinf(p1k);
    }
    float p_l_440 = c440_l * c440_l + s440_l * s440_l;
    float p_l_1k = c1k_l * c1k_l + s1k_l * s1k_l;
    float p_r_440 = c440_r * c440_r + s440_r * s440_r;
    float p_r_1k = c1k_r * c1k_r + s1k_r * s1k_r;
    if (!(p_l_440 > p_l_1k * 4.0f && p_r_1k > p_r_440 * 4.0f)) {
        fprintf(stderr, "[FAIL] %s: channel separation failed (L 440=%.1f vs 1k=%.1f, R 1k=%.1f vs 440=%.1f)\n", label,
                p_l_440, p_l_1k, p_r_1k, p_r_440);
        exit(1);
    }
}

static void run_format_test(oavx_context_t *ctx, oavx_audio_format_t fmt, const char *fmt_name) {
    printf("[*] Testing OAVX_AUDIO_COMPRESSION_ADAPTIVE with %s...\n", fmt_name);

    oavx_stream_config_t tx_cfg = {.name = "AdaptiveAudioTx", .direction = OAVX_DIR_TRANSMIT, .clock_sync = false};
    oavx_stream_t *tx = oavx_stream_open(ctx, &tx_cfg);
    if (!tx) {
        fprintf(stderr, "tx open failed\n");
        exit(1);
    }
    oavx_stream_set_audio_compression(tx, OAVX_AUDIO_COMPRESSION_ADAPTIVE, 128);

    const oavx_endpoint_t *ep = oavx_stream_get_endpoint(tx);
    oavx_stream_config_t rx_cfg = {.name = "AdaptiveAudioRx",
                                   .endpoint = ep->address,
                                   .direction = OAVX_DIR_RECEIVE,
                                   .bandwidth = OAVX_BANDWIDTH_HIGHEST,
                                   .clock_sync = false};
    oavx_stream_t *rx = oavx_stream_open(ctx, &rx_cfg);
    if (!rx) {
        fprintf(stderr, "rx open failed\n");
        exit(1);
    }
    oavx_stream_get_connection_count(tx, 500);

    const uint32_t frames = 480; /* 10 ms @ 48 kHz -> forces 2-frame Opus accumulation & partial flush! */
    float flt_buf[480 * 2];
    int16_t s16_buf[480 * 2];
    int32_t s32_buf[480 * 2];
    for (uint32_t i = 0; i < frames; ++i) {
        float l = 0.5f * sinf(2.0f * (float)M_PI * 440.0f * (float)i / 48000.0f);
        float r = 0.5f * sinf(2.0f * (float)M_PI * 1000.0f * (float)i / 48000.0f);
        flt_buf[2 * i + 0] = l;
        flt_buf[2 * i + 1] = r;
        s16_buf[2 * i + 0] = (int16_t)(l * 32767.0f);
        s16_buf[2 * i + 1] = (int16_t)(r * 32767.0f);
        s32_buf[2 * i + 0] = (int32_t)((double)l * 2147483647.0);
        s32_buf[2 * i + 1] = (int32_t)((double)r * 2147483647.0);
    }
    void *buf = (fmt == OAVX_AUDIO_FMT_FLT_INTERLEAVED)   ? (void *)flt_buf
                : (fmt == OAVX_AUDIO_FMT_S16_INTERLEAVED) ? (void *)s16_buf
                                                          : (void *)s32_buf;

    uint8_t *vbuf = (uint8_t *)calloc(3840 * 2160 * 4, 1);
    int64_t last_pts = -1;
    int p1_480 = 0, p2_960 = 0, p3_960_flush = 0, p3_480 = 0;
    uint64_t sample_idx = 0;

    /* Phase 1: Uncompressed (clean queue) */
    for (int k = 0; k < 6; ++k) {
        oavx_audio_frame_t aout = {.sample_rate = 48000,
                                   .channels = 2,
                                   .frames = frames,
                                   .format = fmt,
                                   .planes = {buf},
                                   .pts_ns = (int64_t)(sample_idx * 1000000000ULL / 48000ULL)};
        oavx_stream_send_audio(tx, &aout);
        sample_idx += frames;
        sleep_ms(12);

        oavx_audio_frame_t ain;
        memset(&ain, 0, sizeof(ain));
        while (oavx_stream_receive(rx, NULL, &ain, NULL, 20) == OAVX_FRAME_TYPE_AUDIO) {
            if (ain.pts_ns <= last_pts) {
                fprintf(stderr, "[FAIL] %s Phase1 PTS jump: %lld <= %lld\n", fmt_name, (long long)ain.pts_ns,
                        (long long)last_pts);
                exit(1);
            }
            last_pts = ain.pts_ns;
            if (ain.frames == 480) p1_480++;
            check_tone_separation((const float *)ain.planes[0], (const float *)ain.planes[1], ain.frames, "Phase1");
            oavx_stream_release_audio(rx, &ain);
        }
    }

    /* Phase 2: Induce queue congestion via 4K video frames so queue_count > 0 -> triggers Opus compression */
    oavx_video_frame_t vf_burst = {.width = 3840,
                                   .height = 2160,
                                   .fourcc = OAVX_FOURCC_VIDEO_TYPE_BGRA,
                                   .planes = {vbuf},
                                   .strides = {3840 * 4},
                                   .framerate = {30, 1},
                                   .pts_ns = 0};
    for (int v = 0; v < 4; ++v) {
        vf_burst.pts_ns = (int64_t)v * 33333333LL;
        oavx_stream_send_video(tx, &vf_burst);
    }

    /* Send odd number (7) of 480-sample audio frames while queue is busy so 1 partial 480-sample remains in accumulator
     */
    for (int k = 0; k < 7; ++k) {
        vf_burst.pts_ns = (int64_t)(4 + k) * 33333333LL;
        oavx_stream_send_video(tx, &vf_burst);
        oavx_audio_frame_t aout = {.sample_rate = 48000,
                                   .channels = 2,
                                   .frames = frames,
                                   .format = fmt,
                                   .planes = {buf},
                                   .pts_ns = (int64_t)(sample_idx * 1000000000ULL / 48000ULL)};
        oavx_stream_send_audio(tx, &aout);
        sample_idx += frames;
    }

    /* Drain all video + Phase 2 compressed audio completely */
    for (int d = 0; d < 60; ++d) {
        oavx_video_frame_t vf;
        oavx_audio_frame_t ain;
        memset(&vf, 0, sizeof(vf));
        memset(&ain, 0, sizeof(ain));
        oavx_frame_type_t ft = oavx_stream_receive(rx, &vf, &ain, NULL, 15);
        if (ft == OAVX_FRAME_TYPE_VIDEO) {
            oavx_stream_release_video(rx, &vf);
        } else if (ft == OAVX_FRAME_TYPE_AUDIO) {
            if (ain.pts_ns <= last_pts) {
                fprintf(stderr, "[FAIL] %s Phase2 PTS jump: %lld <= %lld\n", fmt_name, (long long)ain.pts_ns,
                        (long long)last_pts);
                exit(1);
            }
            last_pts = ain.pts_ns;
            if (ain.frames == 960) p2_960++;
            check_tone_separation((const float *)ain.planes[0], (const float *)ain.planes[1], ain.frames, "Phase2");
            oavx_stream_release_audio(rx, &ain);
        }
    }

    /* Phase 3: Link cleared -> first send triggers flush of partial Opus accumulator + switch back to uncompressed */
    sleep_ms(50);
    for (int k = 0; k < 6; ++k) {
        oavx_audio_frame_t aout = {.sample_rate = 48000,
                                   .channels = 2,
                                   .frames = frames,
                                   .format = fmt,
                                   .planes = {buf},
                                   .pts_ns = (int64_t)(sample_idx * 1000000000ULL / 48000ULL)};
        oavx_stream_send_audio(tx, &aout);
        sample_idx += frames;
        sleep_ms(15);

        oavx_audio_frame_t ain;
        memset(&ain, 0, sizeof(ain));
        while (oavx_stream_receive(rx, NULL, &ain, NULL, 20) == OAVX_FRAME_TYPE_AUDIO) {
            if (ain.pts_ns <= last_pts) {
                fprintf(stderr, "[FAIL] %s Phase3 PTS jump: %lld <= %lld\n", fmt_name, (long long)ain.pts_ns,
                        (long long)last_pts);
                exit(1);
            }
            last_pts = ain.pts_ns;
            if (ain.frames == 960)
                p3_960_flush++;
            else if (ain.frames == 480)
                p3_480++;
            check_tone_separation((const float *)ain.planes[0], (const float *)ain.planes[1], ain.frames, "Phase3");
            oavx_stream_release_audio(rx, &ain);
        }
    }

    bool has_opus = avx_audio_codec_has_opus();
    printf("  [+] %s PASSED (opus=%d): p1_480=%d, p2_960=%d, p3_flush_960=%d, p3_480=%d, monotonic PTS up to %lld ns\n",
           fmt_name, (int)has_opus, p1_480, p2_960, p3_960_flush, p3_480, (long long)last_pts);
    if (p1_480 < 5 || p3_480 < 5 || (has_opus && (p2_960 < 2 || p3_960_flush != 1))) {
        fprintf(stderr, "[FAIL] %s: expected p1_480>=5, p3_480>=5%s\n", fmt_name,
                has_opus ? ", p2_960>=2, p3_flush_960==1" : "");
        exit(1);
    }

    free(vbuf);
    oavx_stream_close(rx);
    oavx_stream_close(tx);
}

int main(void) {
    oavx_context_t *ctx = oavx_context_create();
    if (!ctx) return 1;

    run_format_test(ctx, OAVX_AUDIO_FMT_FLT_INTERLEAVED, "FLT_INTERLEAVED");
    run_format_test(ctx, OAVX_AUDIO_FMT_S16_INTERLEAVED, "S16_INTERLEAVED");
    run_format_test(ctx, OAVX_AUDIO_FMT_S32_INTERLEAVED, "S32_INTERLEAVED");

    oavx_context_destroy(ctx);
    printf("[PASS] Adaptive audio transitions verified for all 3 interleaved formats\n");
    return 0;
}
