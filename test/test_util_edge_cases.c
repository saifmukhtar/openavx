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

int main(void) {
    printf("=== OpenAVX Utility Converters Edge Cases (NaN/Inf & 6/16/32-ch Padded Stride) ===\n");

    /* 1. NaN / +Inf / -Inf inputs to _16s, _32s, _32f */
    {
        float ch0[4] = {NAN, INFINITY, -INFINITY, 0.5f};
        float ch1[4] = {-NAN, -INFINITY, INFINITY, -0.5f};
        oavx_audio_frame_t src = {.sample_rate = 48000,
                                  .channels = 2,
                                  .frames = 4,
                                  .format = OAVX_AUDIO_FMT_FLT_PLANAR,
                                  .planes = {ch0, ch1}};
        int16_t out16[8];
        int32_t out32[8];
        float out32f[8];
        oavx_audio_frame_interleaved_16s_t d16 = {.data = out16};
        oavx_audio_frame_interleaved_32s_t d32 = {.data = out32};
        oavx_audio_frame_interleaved_32f_t d32f = {.data = out32f};

        oavx_util_audio_to_interleaved_16s(&src, &d16);
        oavx_util_audio_to_interleaved_32s(&src, &d32);
        oavx_util_audio_to_interleaved_32f(&src, &d32f);

        printf("  [NaN/Inf] _16s out: [%d, %d, %d, %d, %d, %d, %d, %d]\n", out16[0], out16[1], out16[2], out16[3],
               out16[4], out16[5], out16[6], out16[7]);
        printf("  [NaN/Inf] _32s out: [%d, %d, %d, %d, %d, %d, %d, %d]\n", out32[0], out32[1], out32[2], out32[3],
               out32[4], out32[5], out32[6], out32[7]);
    }

    /* 2. Multi-channel (6, 16, 32) with padded stride_bytes (single-buffer & explicit planes) */
    const uint16_t ch_counts[3] = {6, 16, 32};
    for (int ci = 0; ci < 3; ++ci) {
        uint16_t ch = ch_counts[ci];
        uint32_t frames = 128;
        uint32_t stride_floats = frames + 32;
        float *padded = (float *)calloc((size_t)ch * stride_floats, sizeof(float));
        for (uint16_t c = 0; c < ch; ++c) {
            for (uint32_t i = 0; i < frames; ++i) {
                padded[(size_t)c * stride_floats + i] = ((float)(c + 1) / (float)(ch + 1)) * ((i & 1) ? 0.8f : -0.8f);
            }
            for (uint32_t i = frames; i < stride_floats; ++i) {
                padded[(size_t)c * stride_floats + i] = 999.0f; /* Sentinel padding */
            }
        }

        for (int mode = 0; mode < 2; ++mode) {
            oavx_audio_frame_t src = {.sample_rate = 48000,
                                      .channels = ch,
                                      .frames = frames,
                                      .format = OAVX_AUDIO_FMT_FLT_PLANAR,
                                      .stride_bytes = stride_floats * sizeof(float)};
            if (mode == 0) {
                src.planes[0] = padded; /* Single-buffer planar */
            } else {
                for (uint16_t c = 0; c < ch; ++c) {
                    src.planes[c] = padded + (size_t)c * stride_floats;
                }
            }

            int16_t *o16 = (int16_t *)malloc((size_t)ch * frames * sizeof(int16_t));
            int32_t *o32 = (int32_t *)malloc((size_t)ch * frames * sizeof(int32_t));
            float *o32f = (float *)malloc((size_t)ch * frames * sizeof(float));
            oavx_audio_frame_interleaved_16s_t d16 = {.data = o16};
            oavx_audio_frame_interleaved_32s_t d32 = {.data = o32};
            oavx_audio_frame_interleaved_32f_t d32f = {.data = o32f};

            oavx_util_audio_to_interleaved_16s(&src, &d16);
            oavx_util_audio_to_interleaved_32s(&src, &d32);
            oavx_util_audio_to_interleaved_32f(&src, &d32f);

            for (uint32_t i = 0; i < frames; ++i) {
                for (uint16_t c = 0; c < ch; ++c) {
                    float exp_f = padded[(size_t)c * stride_floats + i];
                    if (fabsf(o32f[(size_t)i * ch + c] - exp_f) > 1e-6f) {
                        fprintf(stderr, "[FAIL] _32f ch=%u mode=%d mismatch\n", ch, mode);
                        return 1;
                    }
                    int16_t exp_16 = (int16_t)roundf(exp_f * 32767.0f);
                    if (abs((int)o16[(size_t)i * ch + c] - (int)exp_16) > 1) {
                        fprintf(stderr, "[FAIL] _16s ch=%u mode=%d mismatch\n", ch, mode);
                        return 1;
                    }
                    int32_t exp_32 = (int32_t)round((double)exp_f * 2147483647.0);
                    if (llabs((int64_t)o32[(size_t)i * ch + c] - (int64_t)exp_32) > 2) {
                        fprintf(stderr, "[FAIL] _32s ch=%u mode=%d mismatch\n", ch, mode);
                        return 1;
                    }
                }
            }

            free(o16);
            free(o32);
            free(o32f);
        }
        free(padded);
        printf("  [+] %u-ch padded stride_bytes (_16s, _32s, _32f): PASSED\n", ch);
    }

    printf("[PASS] Utility converter edge cases completed\n");
    return 0;
}
