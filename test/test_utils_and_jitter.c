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
#include <limits.h>
#include "openavx.h"
#include "avx_platform.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static void sleep_ms(long ms) {
    avx_sleep_ms((uint32_t)ms);
}

static void test_receive_util_converters(oavx_context_t *ctx) {
    printf("[1] Testing oavx_util_audio_to_interleaved_16s & _32s on live loopback...\n");

    oavx_stream_config_t tx_cfg = {.name = "UtilConvTx", .direction = OAVX_DIR_TRANSMIT, .clock_sync = false};
    oavx_stream_t *tx = oavx_stream_open(ctx, &tx_cfg);
    const oavx_endpoint_t *ep = oavx_stream_get_endpoint(tx);
    oavx_stream_config_t rx_cfg = {.name = "UtilConvRx",
                                   .endpoint = ep->address,
                                   .direction = OAVX_DIR_RECEIVE,
                                   .bandwidth = OAVX_BANDWIDTH_HIGHEST,
                                   .clock_sync = false};
    oavx_stream_t *rx = oavx_stream_open(ctx, &rx_cfg);
    oavx_stream_get_connection_count(tx, 500);

    const uint32_t frames = 960;
    int16_t s16_tx[960 * 2];
    int32_t s32_tx[960 * 2];
    for (uint32_t i = 0; i < frames; ++i) {
        float l = 0.5f * sinf(2.0f * (float)M_PI * 440.0f * (float)i / 48000.0f);
        float r = 0.5f * sinf(2.0f * (float)M_PI * 1000.0f * (float)i / 48000.0f);
        s16_tx[2 * i + 0] = (int16_t)(l * 32767.0f);
        s16_tx[2 * i + 1] = (int16_t)(r * 32767.0f);
        s32_tx[2 * i + 0] = (int32_t)((double)l * 2147483647.0);
        s32_tx[2 * i + 1] = (int32_t)((double)r * 2147483647.0);
    }
    /* Inject full-scale +/-1.0 boundary samples at frames 0..1 */
    s16_tx[0] = INT16_MIN;
    s16_tx[1] = INT16_MAX;
    s32_tx[0] = INT32_MIN;
    s32_tx[1] = INT32_MAX;

    /* Test 16s roundtrip */
    int got16 = 0;
    for (int k = 0; k < 5 && !got16; ++k) {
        oavx_audio_frame_t aout = {.sample_rate = 48000,
                                   .channels = 2,
                                   .frames = frames,
                                   .format = OAVX_AUDIO_FMT_S16_INTERLEAVED,
                                   .planes = {s16_tx},
                                   .pts_ns = k * 20000000LL};
        oavx_stream_send_audio(tx, &aout);
        oavx_audio_frame_t ain;
        memset(&ain, 0, sizeof(ain));
        if (oavx_stream_receive(rx, NULL, &ain, NULL, 100) == OAVX_FRAME_TYPE_AUDIO && ain.frames == frames) {
            int16_t s16_out[960 * 2];
            oavx_audio_frame_interleaved_16s_t dst16 = {.data = s16_out};
            oavx_util_audio_to_interleaved_16s(&ain, &dst16);
            if (dst16.channels != 2 || dst16.frames != frames || dst16.sample_rate != 48000) {
                fprintf(stderr, "[FAIL] _16s metadata mismatch\n");
                exit(1);
            }
            /* INT16_MIN (-32768) * 32767/32768 -> -32767; max diff across all samples <= 1 LSB */
            int max_diff = 0;
            for (uint32_t i = 0; i < frames * 2; ++i) {
                int d = abs((int)s16_out[i] - (int)s16_tx[i]);
                if (d > max_diff) max_diff = d;
            }
            if (max_diff > 1) {
                fprintf(stderr, "[FAIL] _16s max_diff=%d > 1 LSB\n", max_diff);
                exit(1);
            }
            printf("  [+] oavx_util_audio_to_interleaved_16s: max_err=%d LSB (boundary: %d -> %d, %d -> %d)\n",
                   max_diff, s16_tx[0], s16_out[0], s16_tx[1], s16_out[1]);
            oavx_stream_release_audio(rx, &ain);
            got16 = 1;
        }
    }
    if (!got16) {
        fprintf(stderr, "[FAIL] _16s timed out\n");
        exit(1);
    }

    /* Test 32s roundtrip */
    int got32 = 0;
    for (int k = 0; k < 5 && !got32; ++k) {
        oavx_audio_frame_t aout = {.sample_rate = 48000,
                                   .channels = 2,
                                   .frames = frames,
                                   .format = OAVX_AUDIO_FMT_S32_INTERLEAVED,
                                   .planes = {s32_tx},
                                   .pts_ns = (k + 10) * 20000000LL};
        oavx_stream_send_audio(tx, &aout);
        oavx_audio_frame_t ain;
        memset(&ain, 0, sizeof(ain));
        if (oavx_stream_receive(rx, NULL, &ain, NULL, 100) == OAVX_FRAME_TYPE_AUDIO && ain.frames == frames) {
            int32_t s32_out[960 * 2];
            oavx_audio_frame_interleaved_32s_t dst32 = {.data = s32_out};
            oavx_util_audio_to_interleaved_32s(&ain, &dst32);
            if (dst32.channels != 2 || dst32.frames != frames || dst32.sample_rate != 48000) {
                fprintf(stderr, "[FAIL] _32s metadata mismatch\n");
                exit(1);
            }
            int64_t max_diff = 0;
            for (uint32_t i = 0; i < frames * 2; ++i) {
                int64_t d = llabs((int64_t)s32_out[i] - (int64_t)s32_tx[i]);
                if (d > max_diff) max_diff = d;
            }
            /* float32 has 24-bit significand (~256 steps at full scale) */
            if (max_diff > 256) {
                fprintf(stderr, "[FAIL] _32s max_diff=%lld > 256\n", (long long)max_diff);
                exit(1);
            }
            printf("  [+] oavx_util_audio_to_interleaved_32s: max_err=%lld (boundary: %d -> %d, %d -> %d)\n",
                   (long long)max_diff, s32_tx[0], s32_out[0], s32_tx[1], s32_out[1]);
            oavx_stream_release_audio(rx, &ain);
            got32 = 1;
        }
    }
    if (!got32) {
        fprintf(stderr, "[FAIL] _32s timed out\n");
        exit(1);
    }

    /* Test clamping on out-of-range [-1.5f, +1.5f] */
    float clip_l[2] = {-1.5f, 1.5f}, clip_r[2] = {1.5f, -1.5f};
    oavx_audio_frame_t clip_src = {.sample_rate = 48000,
                                   .channels = 2,
                                   .frames = 2,
                                   .format = OAVX_AUDIO_FMT_FLT_PLANAR,
                                   .planes = {clip_l, clip_r}};
    int16_t clip16[4];
    int32_t clip32[4];
    oavx_audio_frame_interleaved_16s_t c16 = {.data = clip16};
    oavx_audio_frame_interleaved_32s_t c32 = {.data = clip32};
    oavx_util_audio_to_interleaved_16s(&clip_src, &c16);
    oavx_util_audio_to_interleaved_32s(&clip_src, &c32);
    if (clip16[0] != INT16_MIN || clip16[1] != INT16_MAX || clip32[0] != INT32_MIN || clip32[1] != INT32_MAX) {
        fprintf(stderr, "[FAIL] clamping failed: 16s=[%d,%d] 32s=[%d,%d]\n", clip16[0], clip16[1], clip32[0],
                clip32[1]);
        exit(1);
    }
    printf("  [+] Clamping [-1.5f, +1.5f] -> [MIN, MAX] verified for _16s & _32s\n");

    oavx_stream_close(rx);
    oavx_stream_close(tx);
}

static void test_heavy_jitter_framesync(oavx_context_t *ctx) {
    printf("[2] Testing Heavy Network Jitter (bursts + 55 ms stalls) with FrameSync...\n");

    oavx_stream_config_t tx_cfg = {.name = "JitterAudioTx", .direction = OAVX_DIR_TRANSMIT, .clock_sync = false};
    oavx_stream_t *tx = oavx_stream_open(ctx, &tx_cfg);
    const oavx_endpoint_t *ep = oavx_stream_get_endpoint(tx);
    oavx_stream_config_t rx_cfg = {.name = "JitterAudioRx",
                                   .endpoint = ep->address,
                                   .direction = OAVX_DIR_RECEIVE,
                                   .bandwidth = OAVX_BANDWIDTH_HIGHEST,
                                   .clock_sync = false};
    oavx_stream_t *rx = oavx_stream_open(ctx, &rx_cfg);
    oavx_stream_get_connection_count(tx, 500);

    oavx_framesync_t *fs = oavx_framesync_create(rx);
    const uint32_t frames = 960;
    float *flt_buf = (float *)malloc((size_t)frames * 2 * sizeof(float));

    /* Pre-buffer 4 frames (80 ms) so jitter buffer starts in steady state */
    uint64_t sample_idx = 0;
    for (int p = 0; p < 4; ++p) {
        for (uint32_t i = 0; i < frames; ++i) {
            uint64_t idx = sample_idx + i;
            flt_buf[2 * i + 0] = 0.5f * sinf(2.0f * (float)M_PI * 440.0f * (float)idx / 48000.0f);
            flt_buf[2 * i + 1] = 0.5f * sinf(2.0f * (float)M_PI * 1000.0f * (float)idx / 48000.0f);
        }
        oavx_audio_frame_t af = {.sample_rate = 48000,
                                 .channels = 2,
                                 .frames = frames,
                                 .format = OAVX_AUDIO_FMT_FLT_INTERLEAVED,
                                 .planes = {flt_buf},
                                 .pts_ns = (int64_t)(sample_idx * 1000000000ULL / 48000ULL)};
        oavx_stream_send_audio(tx, &af);
        sample_idx += frames;
        sleep_ms(10);
    }

    int captured = 0, silent_frames = 0;
    double sum_sig = 0.0, sum_err = 0.0;
    /* Alternate: 55 ms stall (0 sends, 2-3 captures) then 3-frame burst */
    for (int round = 0; round < 12; ++round) {
        /* Burst 3 frames back-to-back (0 ms apart) */
        for (int b = 0; b < 3; ++b) {
            for (uint32_t i = 0; i < frames; ++i) {
                uint64_t idx = sample_idx + i;
                flt_buf[2 * i + 0] = 0.5f * sinf(2.0f * (float)M_PI * 440.0f * (float)idx / 48000.0f);
                flt_buf[2 * i + 1] = 0.5f * sinf(2.0f * (float)M_PI * 1000.0f * (float)idx / 48000.0f);
            }
            oavx_audio_frame_t af = {.sample_rate = 48000,
                                     .channels = 2,
                                     .frames = frames,
                                     .format = OAVX_AUDIO_FMT_FLT_INTERLEAVED,
                                     .planes = {flt_buf},
                                     .pts_ns = (int64_t)(sample_idx * 1000000000ULL / 48000ULL)};
            oavx_stream_send_audio(tx, &af);
            sample_idx += frames;
        }

        /* Simulate 55 ms network stall while receiver pulls 3 steady 20 ms frames */
        for (int pull = 0; pull < 3; ++pull) {
            sleep_ms(18);
            oavx_audio_frame_t cap;
            memset(&cap, 0, sizeof(cap));
            oavx_framesync_capture_audio(fs, &cap, 48000, 2, frames);
            if (cap.frames == frames && cap.planes[0] && cap.planes[1]) {
                const float *l = (const float *)cap.planes[0];
                const float *r = (const float *)cap.planes[1];
                float rms_l = 0.0f, rms_r = 0.0f;
                for (uint32_t i = 0; i < frames; ++i) {
                    rms_l += l[i] * l[i];
                    rms_r += r[i] * r[i];
                }
                if (sqrtf(rms_l / frames) < 0.05f || sqrtf(rms_r / frames) < 0.05f) {
                    silent_frames++;
                } else {
                    sum_sig += (double)rms_l;
                    (void)sum_err;
                }
                captured++;
            }
            oavx_framesync_free_audio(fs, &cap);
        }
    }

    printf("  [+] Heavy Jitter FrameSync: captured=%d/36 frames, silent_underruns=%d, queue_depth=%d\n", captured,
           silent_frames, oavx_framesync_audio_queue_depth(fs));
    if (captured != 36 || silent_frames > 2) {
        fprintf(stderr, "[FAIL] Jitter test failed (captured=%d, silent=%d)\n", captured, silent_frames);
        exit(1);
    }

    free(flt_buf);
    oavx_framesync_destroy(fs);
    oavx_stream_close(rx);
    oavx_stream_close(tx);
}

int main(void) {
    oavx_context_t *ctx = oavx_context_create();
    if (!ctx) return 1;
    test_receive_util_converters(ctx);
    test_heavy_jitter_framesync(ctx);
    oavx_context_destroy(ctx);
    printf("[PASS] All Receive Utility Converters & Heavy Jitter Tests PASSED\n");
    return 0;
}
