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

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static void sleep_us(long us) {
    avx_sleep_ms((uint32_t)(us >= 1000 ? us / 1000 : 1));
}

static void fill_sine_frame(float *planar_ch0, float *planar_ch1, uint32_t frames, uint64_t sample_offset,
                            float freq_hz, float amp) {
    for (uint32_t i = 0; i < frames; ++i) {
        double ph = 2.0 * M_PI * (double)freq_hz * (double)(sample_offset + i) / 48000.0;
        float v = (float)(amp * sin(ph));
        planar_ch0[i] = v;
        if (planar_ch1) planar_ch1[i] = v;
    }
}

typedef struct {
    oavx_stream_t *rx;
    avx_mutex_t mu;
    int stop;
    int frames_recv;
    int bad_samples;
    double sum_sq;
    uint64_t total_samples;
    double max_step;
    float prev_sample;
    bool has_prev;
} rx_stats_t;

static void *direct_rx_worker(void *arg) {
    rx_stats_t *st = (rx_stats_t *)arg;
    while (1) {
        avx_mutex_lock(&st->mu);
        int stop = st->stop;
        avx_mutex_unlock(&st->mu);
        if (stop) break;

        oavx_audio_frame_t af;
        memset(&af, 0, sizeof(af));
        if (oavx_stream_receive(st->rx, NULL, &af, NULL, 20) == OAVX_FRAME_TYPE_AUDIO) {
            const float *ch0 = (const float *)af.planes[0];
            st->frames_recv++;
            if (ch0) {
                for (uint32_t i = 0; i < af.frames; ++i) {
                    float s = ch0[i];
                    if (!isfinite(s)) {
                        st->bad_samples++;
                        continue;
                    }
                    st->sum_sq += (double)s * (double)s;
                    st->total_samples++;
                    if (st->has_prev) {
                        double d = fabs((double)s - (double)st->prev_sample);
                        if (d > st->max_step) st->max_step = d;
                    }
                    st->prev_sample = s;
                    st->has_prev = true;
                }
            }
            oavx_stream_release_audio(st->rx, &af);
        }
    }
    return NULL;
}

static void run_direct_test(oavx_context_t *ctx, const char *label, oavx_audio_compression_mode_e comp,
                            oavx_transport_e transport, const char *passphrase, int n_frames) {
    oavx_stream_config_t tx_cfg = {.name = label,
                                   .direction = OAVX_DIR_TRANSMIT,
                                   .clock_sync = false,
                                   .transport = transport,
                                   .passphrase = passphrase};
    oavx_stream_t *tx = oavx_stream_open(ctx, &tx_cfg);
    if (!tx) {
        fprintf(stderr, "[FAIL] %s tx open\n", label);
        exit(1);
    }
    if (comp != OAVX_AUDIO_COMPRESSION_OFF) {
        oavx_stream_set_audio_compression(tx, comp, 128);
    }

    const oavx_endpoint_t *ep = oavx_stream_get_endpoint(tx);
    oavx_stream_config_t rx_cfg = {.name = "NetemRx",
                                   .endpoint = ep->address,
                                   .direction = OAVX_DIR_RECEIVE,
                                   .bandwidth = OAVX_BANDWIDTH_HIGHEST,
                                   .clock_sync = false,
                                   .transport = transport,
                                   .passphrase = passphrase};
    oavx_stream_t *rx = oavx_stream_open(ctx, &rx_cfg);
    if (!rx) {
        fprintf(stderr, "[FAIL] %s rx open\n", label);
        exit(1);
    }
    oavx_stream_get_connection_count(tx, 1000);

    rx_stats_t st;
    memset(&st, 0, sizeof(st));
    st.rx = rx;
    avx_mutex_init(&st.mu);
    avx_thread_t th;
    avx_thread_create(&th, direct_rx_worker, &st);

    const uint32_t frames = 960;
    float *buf = (float *)malloc((size_t)frames * 2 * sizeof(float));

    for (int f = 0; f < n_frames; ++f) {
        fill_sine_frame(buf, buf + frames, frames, (uint64_t)f * frames, 440.0f, 0.5f);
        oavx_audio_frame_t af = {.sample_rate = 48000,
                                 .channels = 2,
                                 .frames = frames,
                                 .format = OAVX_AUDIO_FMT_FLT_PLANAR,
                                 .planes = {buf, buf + frames}};
        oavx_stream_send_audio(tx, &af);
        sleep_us(20000);
    }

    sleep_us(300000); /* allow RUDP NACK / delayed packets to settle */
    avx_mutex_lock(&st.mu);
    st.stop = 1;
    avx_mutex_unlock(&st.mu);
    avx_thread_join(th);

    double rms = st.total_samples > 0 ? sqrt(st.sum_sq / (double)st.total_samples) : 0.0;
    double delivery = 100.0 * (double)st.frames_recv / (double)n_frames;
    printf("  %-24s | sent=%3d recv=%3d (%5.1f%%) | rms=%.4f | max_step=%.4f | nan=%d\n", label, n_frames,
           st.frames_recv, delivery, rms, st.max_step, st.bad_samples);

    free(buf);
    avx_mutex_destroy(&st.mu);
    oavx_stream_close(rx);
    oavx_stream_close(tx);
}

static void run_framesync_blackout_test(oavx_context_t *ctx, const char *label, oavx_audio_compression_mode_e comp,
                                        oavx_transport_e transport, const char *passphrase, bool inject_pause) {
    oavx_stream_config_t tx_cfg = {.name = label,
                                   .direction = OAVX_DIR_TRANSMIT,
                                   .clock_sync = false,
                                   .transport = transport,
                                   .passphrase = passphrase};
    oavx_stream_t *tx = oavx_stream_open(ctx, &tx_cfg);
    if (!tx) {
        fprintf(stderr, "[FAIL] %s tx open\n", label);
        exit(1);
    }
    if (comp != OAVX_AUDIO_COMPRESSION_OFF) {
        oavx_stream_set_audio_compression(tx, comp, 128);
    }

    const oavx_endpoint_t *ep = oavx_stream_get_endpoint(tx);
    oavx_stream_config_t rx_cfg = {.name = "FsNetemRx",
                                   .endpoint = ep->address,
                                   .direction = OAVX_DIR_RECEIVE,
                                   .bandwidth = OAVX_BANDWIDTH_HIGHEST,
                                   .clock_sync = false,
                                   .transport = transport,
                                   .passphrase = passphrase};
    oavx_stream_t *rx = oavx_stream_open(ctx, &rx_cfg);
    if (!rx) {
        fprintf(stderr, "[FAIL] %s rx open\n", label);
        exit(1);
    }
    oavx_stream_get_connection_count(tx, 1000);

    oavx_framesync_t *fs = oavx_framesync_create(rx);
    if (!fs) {
        fprintf(stderr, "[FAIL] %s framesync create\n", label);
        exit(1);
    }

    const uint32_t frames = 960;
    float *tx_buf = (float *)malloc((size_t)frames * 2 * sizeof(float));

    /* Prime jitter cushion */
    for (int f = 0; f < 4; ++f) {
        fill_sine_frame(tx_buf, tx_buf + frames, frames, (uint64_t)f * frames, 440.0f, 0.5f);
        oavx_audio_frame_t af = {.sample_rate = 48000,
                                 .channels = 2,
                                 .frames = frames,
                                 .format = OAVX_AUDIO_FMT_FLT_PLANAR,
                                 .planes = {tx_buf, tx_buf + frames}};
        oavx_stream_send_audio(tx, &af);
        sleep_us(20000);
    }

    int bad_samples = 0;
    int zero_frames = 0;
    double max_step = 0.0;
    double pre_rms = 0.0, post_rms = 0.0;
    float prev_s = 0.0f;
    bool has_prev = false;

    const int total_pulls = 120;
    uint64_t tx_sample_pos = 4 * frames;

    for (int p = 0; p < total_pulls; ++p) {
        bool in_pause = inject_pause && (p >= 40 && p < 52); /* 240 ms blackout */
        if (!in_pause) {
            fill_sine_frame(tx_buf, tx_buf + frames, frames, tx_sample_pos, 440.0f, 0.5f);
            tx_sample_pos += frames;
            oavx_audio_frame_t af = {.sample_rate = 48000,
                                     .channels = 2,
                                     .frames = frames,
                                     .format = OAVX_AUDIO_FMT_FLT_PLANAR,
                                     .planes = {tx_buf, tx_buf + frames}};
            oavx_stream_send_audio(tx, &af);
        }

        oavx_audio_frame_t out_af;
        memset(&out_af, 0, sizeof(out_af));
        oavx_framesync_capture_audio(fs, &out_af, 48000, 2, (int)frames);

        const float *ch0 = (const float *)out_af.planes[0];
        double f_sq = 0.0;
        if (ch0 && out_af.frames > 0) {
            for (uint32_t i = 0; i < out_af.frames; ++i) {
                float s = ch0[i];
                if (!isfinite(s)) {
                    bad_samples++;
                    continue;
                }
                f_sq += (double)s * (double)s;
                if (has_prev) {
                    double d = fabs((double)s - (double)prev_s);
                    if (d > max_step) max_step = d;
                }
                prev_s = s;
                has_prev = true;
            }
        }
        double f_rms = sqrt(f_sq / (double)frames);
        if (f_rms < 1e-6) zero_frames++;
        if (p >= 15 && p < 35) pre_rms += f_rms / 20.0;
        if (p >= 90 && p < 110) post_rms += f_rms / 20.0;

        oavx_framesync_free_audio(fs, &out_af);
        sleep_us(20000);
    }

    printf("  %-24s | pre_rms=%.4f post_rms=%.4f | zero_f=%2d | max_step=%.4f | nan=%d\n", label, pre_rms, post_rms,
           zero_frames, max_step, bad_samples);

    free(tx_buf);
    oavx_framesync_destroy(fs);
    oavx_stream_close(rx);
    oavx_stream_close(tx);
}

int main(int argc, char **argv) {
    const char *profile = (argc > 1) ? argv[1] : "baseline";
    oavx_context_t *ctx = oavx_context_create();
    if (!ctx) {
        fprintf(stderr, "oavx_context_create failed\n");
        return 1;
    }

    printf("=== Netem Audio Test (%s) ===\n", profile);
    run_direct_test(ctx, "RUDP_RAW", OAVX_AUDIO_COMPRESSION_OFF, OAVX_TRANSPORT_RUDP, NULL, 120);
    run_direct_test(ctx, "RUDP_OPUS", OAVX_AUDIO_COMPRESSION_MANUAL, OAVX_TRANSPORT_RUDP, NULL, 120);
    run_direct_test(ctx, "RUDP_E2EE_OPUS", OAVX_AUDIO_COMPRESSION_MANUAL, OAVX_TRANSPORT_RUDP, "netem-secret-key", 120);
    run_direct_test(ctx, "TCP_OPUS", OAVX_AUDIO_COMPRESSION_MANUAL, OAVX_TRANSPORT_TCP, NULL, 120);

    printf("=== Framesync Jitter & Starvation Concealment (%s) ===\n", profile);
    run_framesync_blackout_test(ctx, "FS_RUDP_OPUS_LIVE", OAVX_AUDIO_COMPRESSION_MANUAL, OAVX_TRANSPORT_RUDP, NULL,
                                false);
    run_framesync_blackout_test(ctx, "FS_RUDP_BLACKOUT", OAVX_AUDIO_COMPRESSION_MANUAL, OAVX_TRANSPORT_RUDP, NULL,
                                true);

    oavx_context_destroy(ctx);
    return 0;
}
