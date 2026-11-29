/*
 * SPDX-License-Identifier: AGPL-3.0-or-later WITH Classpath-exception-2.0
 * Copyright (c) 2026 Saif Mukhtar
 */

#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#include <time.h>
#endif
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <math.h>
#include "openavx.h"
#include "avx_platform.h"

static int64_t now_ns_mono(void) {
    return (int64_t)avx_time_ns();
}

static void sleep_us(long us) {
#ifdef _WIN32
    avx_sleep_ms((uint32_t)(us >= 1000 ? us / 1000 : 1));
#else
    struct timespec ts = {.tv_sec = us / 1000000L, .tv_nsec = (us % 1000000L) * 1000L};
    nanosleep(&ts, NULL);
#endif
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
    double *lats_us;
} lat_rx_t;

static void *lat_rx_worker(void *arg) {
    lat_rx_t *lc = (lat_rx_t *)arg;
    while (1) {
        avx_mutex_lock(&lc->mu);
        int st = lc->stop;
        avx_mutex_unlock(&lc->mu);
        if (st) break;

        oavx_audio_frame_t af;
        memset(&af, 0, sizeof(af));
        if (oavx_stream_receive(lc->rx, NULL, &af, NULL, 20) == OAVX_FRAME_TYPE_AUDIO) {
            int64_t t_recv = now_ns_mono();
            if (af.pts_ns > 0 && lc->count < lc->max_count) {
                lc->lats_us[lc->count++] = (double)(t_recv - af.pts_ns) / 1000.0;
            }
            oavx_stream_release_audio(lc->rx, &af);
        }
    }
    return NULL;
}

static void bench_e2e(oavx_context_t *ctx, const char *label, uint16_t channels, oavx_audio_compression_mode_e comp,
                      oavx_transport_e transport, const char *passphrase) {
    oavx_stream_config_t tx_cfg = {.name = label,
                                   .direction = OAVX_DIR_TRANSMIT,
                                   .clock_sync = false,
                                   .transport = transport,
                                   .passphrase = passphrase};
    oavx_stream_t *tx = oavx_stream_open(ctx, &tx_cfg);
    if (comp != OAVX_AUDIO_COMPRESSION_OFF) {
        oavx_stream_set_audio_compression(tx, comp, 128);
    }
    const oavx_endpoint_t *ep = oavx_stream_get_endpoint(tx);

    oavx_stream_config_t rx_cfg = {.name = "LatRx",
                                   .endpoint = ep->address,
                                   .direction = OAVX_DIR_RECEIVE,
                                   .bandwidth = OAVX_BANDWIDTH_HIGHEST,
                                   .clock_sync = false,
                                   .transport = transport,
                                   .passphrase = passphrase};
    oavx_stream_t *rx = oavx_stream_open(ctx, &rx_cfg);
    oavx_stream_get_connection_count(tx, 500);

    enum { WARMUP = 20, N_FRAMES = 400 };
    double lats[N_FRAMES];
    lat_rx_t lc = {.rx = rx, .stop = 0, .count = 0, .max_count = N_FRAMES, .lats_us = lats};
    avx_mutex_init(&lc.mu);
    avx_thread_t th;
    avx_thread_create(&th, lat_rx_worker, &lc);

    const uint32_t frames = 960;
    int16_t *s16 = (int16_t *)calloc((size_t)frames * channels, sizeof(int16_t));
    for (uint32_t i = 0; i < frames * channels; ++i)
        s16[i] = (int16_t)((i & 0xFF) * 32);

    /* Warmup */
    for (int k = 0; k < WARMUP; ++k) {
        oavx_audio_frame_t af = {.sample_rate = 48000,
                                 .channels = channels,
                                 .frames = frames,
                                 .format = OAVX_AUDIO_FMT_S16_INTERLEAVED,
                                 .planes = {s16},
                                 .pts_ns = 0};
        oavx_stream_send_audio(tx, &af);
        sleep_us(2000);
    }
    sleep_us(30000);

    for (int k = 0; k < N_FRAMES; ++k) {
        oavx_audio_frame_t af = {.sample_rate = 48000,
                                 .channels = channels,
                                 .frames = frames,
                                 .format = OAVX_AUDIO_FMT_S16_INTERLEAVED,
                                 .planes = {s16},
                                 .pts_ns = now_ns_mono()};
        oavx_stream_send_audio(tx, &af);
        sleep_us(1500); /* ~667 fps pacing so queues stay non-congested */
    }

    sleep_us(100000);
    avx_mutex_lock(&lc.mu);
    lc.stop = 1;
    avx_mutex_unlock(&lc.mu);
    avx_thread_join(th);
    avx_mutex_destroy(&lc.mu);

    int n = lc.count;
    if (n < 50) {
        printf("  %-26s | received=%d (too few)\n", label, n);
    } else {
        qsort(lats, (size_t)n, sizeof(double), cmp_double);
        double p50 = lats[n / 2];
        double p95 = lats[(n * 95) / 100];
        double p99 = lats[(n * 99) / 100];
        double pmax = lats[n - 1];
        printf("  %-26s | n=%3d | p50=%7.1f us | p95=%7.1f us | p99=%7.1f us | max=%7.1f us\n", label, n, p50, p95, p99,
               pmax);
    }

    free(s16);
    oavx_stream_close(rx);
    oavx_stream_close(tx);
}

static void bench_impulse_delay(oavx_context_t *ctx, const char *label, oavx_audio_compression_mode_e comp,
                                bool use_framesync, uint32_t in_rate, uint32_t out_rate) {
    oavx_stream_config_t tx_cfg = {.name = label, .direction = OAVX_DIR_TRANSMIT, .clock_sync = false};
    oavx_stream_t *tx = oavx_stream_open(ctx, &tx_cfg);
    if (comp != OAVX_AUDIO_COMPRESSION_OFF) {
        oavx_stream_set_audio_compression(tx, comp, 128);
    }
    const oavx_endpoint_t *ep = oavx_stream_get_endpoint(tx);

    oavx_stream_config_t rx_cfg = {.name = "ImpulseRx",
                                   .endpoint = ep->address,
                                   .direction = OAVX_DIR_RECEIVE,
                                   .bandwidth = OAVX_BANDWIDTH_HIGHEST,
                                   .clock_sync = false};
    oavx_stream_t *rx = oavx_stream_open(ctx, &rx_cfg);
    oavx_stream_get_connection_count(tx, 500);

    oavx_framesync_t *fs = use_framesync ? oavx_framesync_create(rx) : NULL;

    const uint32_t chunk_in = in_rate / 50;
    const uint32_t chunk_out = out_rate / 50;
    float *buf = (float *)calloc((size_t)chunk_in * 2, sizeof(float));

    /* Send 10 frames of silence, inject 1.0f impulse at frame 10 sample 0, then 15 more frames */
    int64_t impulse_sample_in = 10 * (int64_t)chunk_in;
    int64_t total_out_samples = 0;
    int64_t peak_out_sample = -1;
    float peak_val = 0.0f;

    for (int f = 0; f < 25; ++f) {
        memset(buf, 0, (size_t)chunk_in * 2 * sizeof(float));
        if (f == 10) {
            buf[0] = 1.0f; /* Left impulse */
            buf[1] = 1.0f; /* Right impulse */
        }
        oavx_audio_frame_t af = {.sample_rate = in_rate,
                                 .channels = 2,
                                 .frames = chunk_in,
                                 .format = OAVX_AUDIO_FMT_FLT_INTERLEAVED,
                                 .planes = {buf},
                                 .pts_ns = (int64_t)f * 20000000LL};
        oavx_stream_send_audio(tx, &af);
        sleep_us(5000);

        if (use_framesync) {
            while (oavx_framesync_audio_queue_depth(fs) >= (int)chunk_in + 32) {
                oavx_audio_frame_t cap;
                memset(&cap, 0, sizeof(cap));
                oavx_framesync_capture_audio(fs, &cap, out_rate, 2, chunk_out);
                if (cap.frames == chunk_out && cap.planes[0]) {
                    const float *l = (const float *)cap.planes[0];
                    for (uint32_t i = 0; i < cap.frames; ++i) {
                        if (fabsf(l[i]) > peak_val) {
                            peak_val = fabsf(l[i]);
                            peak_out_sample = total_out_samples + (int64_t)i;
                        }
                    }
                    total_out_samples += cap.frames;
                }
                oavx_framesync_free_audio(fs, &cap);
            }
        } else {
            oavx_audio_frame_t ain;
            memset(&ain, 0, sizeof(ain));
            while (oavx_stream_receive(rx, NULL, &ain, NULL, 10) == OAVX_FRAME_TYPE_AUDIO) {
                const float *l = (const float *)ain.planes[0];
                for (uint32_t i = 0; i < ain.frames; ++i) {
                    if (fabsf(l[i]) > peak_val) {
                        peak_val = fabsf(l[i]);
                        peak_out_sample = total_out_samples + (int64_t)i;
                    }
                }
                total_out_samples += ain.frames;
                oavx_stream_release_audio(rx, &ain);
            }
        }
    }

    double expected_out_idx = (double)impulse_sample_in * ((double)out_rate / (double)in_rate);
    double lag_samples = (double)peak_out_sample - expected_out_idx;
    double lag_ms = lag_samples * 1000.0 / (double)out_rate;
    printf("  %-26s | peak=%.3f at out_sample=%lld (expected=%.0f) | algorithmic_lag=%+.1f samples (%+.2f ms)\n", label,
           peak_val, (long long)peak_out_sample, expected_out_idx, lag_samples, lag_ms);

    free(buf);
    if (fs) oavx_framesync_destroy(fs);
    oavx_stream_close(rx);
    oavx_stream_close(tx);
}

int main(void) {
    oavx_context_t *ctx = oavx_context_create();
    if (!ctx) return 1;

    printf("=== 1. End-to-End Audio Loopback Latency (960f / 20ms @ 48kHz S16) ===\n");
    bench_e2e(ctx, "TCP_2CH_RAW_AVXA", 2, OAVX_AUDIO_COMPRESSION_OFF, OAVX_TRANSPORT_TCP, NULL);
    bench_e2e(ctx, "TCP_2CH_OPUS_AVXO", 2, OAVX_AUDIO_COMPRESSION_MANUAL, OAVX_TRANSPORT_TCP, NULL);
    bench_e2e(ctx, "TCP_16CH_ADPCM_AVXO", 16, OAVX_AUDIO_COMPRESSION_MANUAL, OAVX_TRANSPORT_TCP, NULL);
    bench_e2e(ctx, "RUDP_2CH_RAW", 2, OAVX_AUDIO_COMPRESSION_OFF, OAVX_TRANSPORT_RUDP, NULL);
    bench_e2e(ctx, "RUDP_2CH_E2EE_RAW", 2, OAVX_AUDIO_COMPRESSION_OFF, OAVX_TRANSPORT_RUDP, "lat-e2ee-key");
    bench_e2e(ctx, "RUDP_2CH_E2EE_OPUS", 2, OAVX_AUDIO_COMPRESSION_MANUAL, OAVX_TRANSPORT_RUDP, "lat-e2ee-key");

    printf("\n=== 2. Impulse / Algorithmic Delay (Silence + 1.0f Dirac Impulse) ===\n");
    bench_impulse_delay(ctx, "IMPULSE_TCP_RAW", OAVX_AUDIO_COMPRESSION_OFF, false, 48000, 48000);
    bench_impulse_delay(ctx, "IMPULSE_TCP_OPUS", OAVX_AUDIO_COMPRESSION_MANUAL, false, 48000, 48000);
    bench_impulse_delay(ctx, "IMPULSE_FRAMESYNC_48K", OAVX_AUDIO_COMPRESSION_OFF, true, 48000, 48000);
    bench_impulse_delay(ctx, "IMPULSE_FRAMESYNC_44_48K", OAVX_AUDIO_COMPRESSION_OFF, true, 44100, 48000);

    oavx_context_destroy(ctx);
    return 0;
}
