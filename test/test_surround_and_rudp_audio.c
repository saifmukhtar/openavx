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

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static float tone_power(const float *buf, uint32_t frames, float freq_hz) {
    float c = 0.0f, s = 0.0f;
    for (uint32_t i = 0; i < frames; ++i) {
        float ph = 2.0f * (float)M_PI * freq_hz * (float)i / 48000.0f;
        c += buf[i] * cosf(ph);
        s += buf[i] * sinf(ph);
    }
    return c * c + s * s;
}

static void run_surround_test(oavx_context_t *ctx, uint16_t channels, oavx_audio_channel_mask_t expected_mask,
                              oavx_audio_format_t fmt, oavx_audio_compression_mode_e comp, oavx_transport_e transport,
                              const char *passphrase, const char *label) {
    printf("[*] Testing %s (ch=%u, comp=%d, transport=%s, e2ee=%s)...\n", label, channels, (int)comp,
           transport == OAVX_TRANSPORT_RUDP ? "RUDP" : "TCP", passphrase ? "ON" : "OFF");

    static const float freqs[8] = {300.0f, 500.0f, 700.0f, 120.0f, 1100.0f, 1400.0f, 1700.0f, 2000.0f};

    oavx_stream_config_t tx_cfg = {.name = label,
                                   .direction = OAVX_DIR_TRANSMIT,
                                   .clock_sync = false,
                                   .transport = transport,
                                   .passphrase = passphrase};
    oavx_stream_t *tx = oavx_stream_open(ctx, &tx_cfg);
    if (!tx) {
        fprintf(stderr, "[FAIL] tx open failed\n");
        exit(1);
    }
    if (comp != OAVX_AUDIO_COMPRESSION_OFF) {
        oavx_stream_set_audio_compression(tx, comp, 256);
    }

    const oavx_endpoint_t *ep = oavx_stream_get_endpoint(tx);
    oavx_stream_config_t rx_cfg = {.name = "SurroundRx",
                                   .endpoint = ep->address,
                                   .direction = OAVX_DIR_RECEIVE,
                                   .bandwidth = OAVX_BANDWIDTH_HIGHEST,
                                   .clock_sync = false,
                                   .transport = transport,
                                   .passphrase = passphrase};
    oavx_stream_t *rx = oavx_stream_open(ctx, &rx_cfg);
    if (!rx) {
        fprintf(stderr, "[FAIL] rx open failed\n");
        exit(1);
    }
    oavx_stream_get_connection_count(tx, 500);

    const uint32_t frames = 960;
    float *flt_in = (float *)malloc((size_t)frames * channels * sizeof(float));
    int16_t *s16_in = (int16_t *)malloc((size_t)frames * channels * sizeof(int16_t));
    int32_t *s32_in = (int32_t *)malloc((size_t)frames * channels * sizeof(int32_t));

    for (uint32_t i = 0; i < frames; ++i) {
        for (uint16_t c = 0; c < channels; ++c) {
            float v = 0.35f * sinf(2.0f * (float)M_PI * freqs[c] * (float)i / 48000.0f);
            flt_in[(size_t)i * channels + c] = v;
            s16_in[(size_t)i * channels + c] = (int16_t)(v * 32767.0f);
            s32_in[(size_t)i * channels + c] = (int32_t)((double)v * 2147483647.0);
        }
    }
    void *buf = (fmt == OAVX_AUDIO_FMT_FLT_INTERLEAVED)   ? (void *)flt_in
                : (fmt == OAVX_AUDIO_FMT_S16_INTERLEAVED) ? (void *)s16_in
                                                          : (void *)s32_in;

    int got = 0;
    for (int k = 0; k < 20 && !got; ++k) {
        oavx_audio_frame_t aout = {.sample_rate = 48000,
                                   .channels = channels,
                                   .frames = frames,
                                   .format = fmt,
                                   .planes = {buf},
                                   .pts_ns = (int64_t)k * 20000000LL,
                                   .channel_mask = expected_mask};
        oavx_stream_send_audio(tx, &aout);

        oavx_audio_frame_t ain;
        memset(&ain, 0, sizeof(ain));
        if (oavx_stream_receive(rx, NULL, &ain, NULL, 150) == OAVX_FRAME_TYPE_AUDIO && ain.frames == frames) {
            if (ain.channels != channels) {
                fprintf(stderr, "[FAIL] %s: expected %u channels, got %u\n", label, channels, ain.channels);
                exit(1);
            }
            if (ain.channel_mask != expected_mask) {
                fprintf(stderr, "[FAIL] %s: expected mask 0x%llx, got 0x%llx\n", label,
                        (unsigned long long)expected_mask, (unsigned long long)ain.channel_mask);
                exit(1);
            }
            for (uint16_t c = 0; c < channels; ++c) {
                const float *pc = (const float *)ain.planes[c];
                if (!pc) {
                    fprintf(stderr, "[FAIL] %s: NULL plane %u\n", label, c);
                    exit(1);
                }
                float self_pwr = tone_power(pc, frames, freqs[c]);
                for (uint16_t other = 0; other < channels; ++other) {
                    if (other == c) continue;
                    float other_pwr = tone_power(pc, frames, freqs[other]);
                    if (!(self_pwr > other_pwr * 4.0f)) {
                        fprintf(stderr, "[FAIL] %s ch%u (%.0f Hz): self=%.1f vs ch%u (%.0f Hz)=%.1f\n", label, c,
                                freqs[c], self_pwr, other, freqs[other], other_pwr);
                        exit(1);
                    }
                }
            }
            oavx_stream_release_audio(rx, &ain);
            got = 1;
        }
    }
    if (!got) {
        fprintf(stderr, "[FAIL] %s: timed out waiting for audio\n", label);
        exit(1);
    }

    free(flt_in);
    free(s16_in);
    free(s32_in);
    oavx_stream_close(rx);
    oavx_stream_close(tx);
    printf("  [+] %s PASSED\n", label);
}

int main(void) {
    printf("=== OpenAVX 5.1/7.1 Surround & RUDP+E2EE Audio Loopback Tests ===\n");
    oavx_context_t *ctx = oavx_context_create();
    if (!ctx) return 1;

    /* 5.1 Surround (6-ch) Opus & Uncompressed over TCP */
    run_surround_test(ctx, 6, OAVX_AUDIO_MASK_5_1, OAVX_AUDIO_FMT_S16_INTERLEAVED, OAVX_AUDIO_COMPRESSION_OFF,
                      OAVX_TRANSPORT_TCP, NULL, "5.1_S16_TCP_RAW");
    run_surround_test(ctx, 6, OAVX_AUDIO_MASK_5_1, OAVX_AUDIO_FMT_S16_INTERLEAVED, OAVX_AUDIO_COMPRESSION_MANUAL,
                      OAVX_TRANSPORT_TCP, NULL, "5.1_S16_TCP_OPUS");

    /* 7.1 Surround (8-ch) Opus & Uncompressed over TCP */
    run_surround_test(ctx, 8, OAVX_AUDIO_MASK_7_1, OAVX_AUDIO_FMT_FLT_INTERLEAVED, OAVX_AUDIO_COMPRESSION_OFF,
                      OAVX_TRANSPORT_TCP, NULL, "7.1_FLT_TCP_RAW");
    run_surround_test(ctx, 8, OAVX_AUDIO_MASK_7_1, OAVX_AUDIO_FMT_S32_INTERLEAVED, OAVX_AUDIO_COMPRESSION_MANUAL,
                      OAVX_TRANSPORT_TCP, NULL, "7.1_S32_TCP_OPUS");

    /* RUDP Audio (Plaintext + ChaCha20-Poly1305 E2EE, Stereo + 5.1, Raw + Opus) */
    run_surround_test(ctx, 2, OAVX_AUDIO_MASK_STEREO, OAVX_AUDIO_FMT_S16_INTERLEAVED, OAVX_AUDIO_COMPRESSION_OFF,
                      OAVX_TRANSPORT_RUDP, NULL, "2.0_S16_RUDP_RAW");
    run_surround_test(ctx, 2, OAVX_AUDIO_MASK_STEREO, OAVX_AUDIO_FMT_S16_INTERLEAVED, OAVX_AUDIO_COMPRESSION_OFF,
                      OAVX_TRANSPORT_RUDP, "openavx-e2ee-test", "2.0_S16_RUDP_E2EE_RAW");
    run_surround_test(ctx, 2, OAVX_AUDIO_MASK_STEREO, OAVX_AUDIO_FMT_S16_INTERLEAVED, OAVX_AUDIO_COMPRESSION_MANUAL,
                      OAVX_TRANSPORT_RUDP, "openavx-e2ee-test", "2.0_S16_RUDP_E2EE_OPUS");
    run_surround_test(ctx, 6, OAVX_AUDIO_MASK_5_1, OAVX_AUDIO_FMT_FLT_INTERLEAVED, OAVX_AUDIO_COMPRESSION_MANUAL,
                      OAVX_TRANSPORT_RUDP, "openavx-e2ee-test", "5.1_FLT_RUDP_E2EE_OPUS");

    oavx_context_destroy(ctx);
    printf("[PASS] All 5.1/7.1 Surround & RUDP+E2EE Audio Tests PASSED\n");
    return 0;
}
