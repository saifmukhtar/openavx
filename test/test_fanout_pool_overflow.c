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

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static void sleep_ms(long ms) {
    avx_sleep_ms((uint32_t)ms);
}

typedef struct {
    oavx_stream_t *rx;
    avx_mutex_t mu;
    int stop;
    int audio_ok;
    int video_ok;
    int64_t last_audio_pts;
} fast_rx_ctx_t;

static void *fast_rx_worker(void *arg) {
    fast_rx_ctx_t *fc = (fast_rx_ctx_t *)arg;
    while (1) {
        avx_mutex_lock(&fc->mu);
        int st = fc->stop;
        avx_mutex_unlock(&fc->mu);
        if (st) break;

        oavx_video_frame_t vf;
        oavx_audio_frame_t af;
        memset(&vf, 0, sizeof(vf));
        memset(&af, 0, sizeof(af));
        oavx_frame_type_t ft = oavx_stream_receive(fc->rx, &vf, &af, NULL, 10);
        if (ft == OAVX_FRAME_TYPE_VIDEO) {
            fc->video_ok++;
            oavx_stream_release_video(fc->rx, &vf);
        } else if (ft == OAVX_FRAME_TYPE_AUDIO) {
            if (af.pts_ns <= fc->last_audio_pts) {
                fprintf(stderr, "[FAIL] fast_rx PTS jump: %lld <= %lld\n", (long long)af.pts_ns,
                        (long long)fc->last_audio_pts);
                exit(1);
            }
            fc->last_audio_pts = af.pts_ns;

            /* Verify 440 Hz L / 1000 Hz R integrity on every frame */
            const float *l = (const float *)af.planes[0];
            const float *r = (const float *)af.planes[1];
            float c440_l = 0, s440_l = 0, c1k_l = 0, s1k_l = 0;
            float c440_r = 0, s440_r = 0, c1k_r = 0, s1k_r = 0;
            for (uint32_t i = 0; i < af.frames; ++i) {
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
            float pl440 = c440_l * c440_l + s440_l * s440_l;
            float pl1k = c1k_l * c1k_l + s1k_l * s1k_l;
            float pr440 = c440_r * c440_r + s440_r * s440_r;
            float pr1k = c1k_r * c1k_r + s1k_r * s1k_r;
            if (!(pl440 > pl1k * 4.0f && pr1k > pr440 * 4.0f)) {
                fprintf(stderr, "[FAIL] fast_rx channel separation failed on frame %d\n", fc->audio_ok);
                exit(1);
            }
            fc->audio_ok++;
            oavx_stream_release_audio(fc->rx, &af);
        }
    }
    return NULL;
}

static void drain_briefly(oavx_stream_t *rx, int max_ms) {
    for (int t = 0; t < max_ms; t += 5) {
        oavx_video_frame_t vf;
        oavx_audio_frame_t af;
        memset(&vf, 0, sizeof(vf));
        memset(&af, 0, sizeof(af));
        oavx_frame_type_t ft = oavx_stream_receive(rx, &vf, &af, NULL, 5);
        if (ft == OAVX_FRAME_TYPE_VIDEO)
            oavx_stream_release_video(rx, &vf);
        else if (ft == OAVX_FRAME_TYPE_AUDIO)
            oavx_stream_release_audio(rx, &af);
        else
            break;
    }
}

int main(void) {
    printf("=== Real 1-to-N Fanout + Slow-Client audio_pool[64] Overflow Test ===\n");
    oavx_context_t *ctx = oavx_context_create();
    if (!ctx) return 1;

    oavx_stream_config_t tx_cfg = {.name = "FanoutOverflowTx", .direction = OAVX_DIR_TRANSMIT, .clock_sync = false};
    oavx_stream_t *tx = oavx_stream_open(ctx, &tx_cfg);
    if (!tx) return 1;

    const oavx_endpoint_t *ep = oavx_stream_get_endpoint(tx);

    /* 1. Connect 1 fast receiver + 5 staggered slow receivers (5 * 16 queue = 80 > 64 audio_pool slots) */
    oavx_stream_config_t rx_cfg = {.name = "FastRx",
                                   .endpoint = ep->address,
                                   .direction = OAVX_DIR_RECEIVE,
                                   .bandwidth = OAVX_BANDWIDTH_HIGHEST,
                                   .clock_sync = false};
    oavx_stream_t *rx_fast = oavx_stream_open(ctx, &rx_cfg);
    if (!rx_fast) return 1;

    enum { N_SLOW = 5 };
    oavx_stream_t *rx_slow[N_SLOW];
    for (int s = 0; s < N_SLOW; ++s) {
        rx_cfg.name = "SlowRx";
        rx_slow[s] = oavx_stream_open(ctx, &rx_cfg);
        if (!rx_slow[s]) return 1;
    }
    oavx_stream_get_connection_count(tx, 500);

    fast_rx_ctx_t fc = {.rx = rx_fast, .stop = 0, .audio_ok = 0, .video_ok = 0, .last_audio_pts = -1};
    avx_mutex_init(&fc.mu);
    avx_thread_t fast_th;
    avx_thread_create(&fast_th, fast_rx_worker, &fc);

    /* Large 1080p BGRA frames (~8.3 MB) fill TCP send buffers quickly so slow receivers truly stall in send() */
    const uint32_t vw = 1920, vh = 1080;
    uint8_t *vbuf = (uint8_t *)calloc((size_t)vw * vh * 4, 1);

    /* 9600-sample audio packets (~76.8 KB planar) */
    const uint32_t aframes = 4800;
    int16_t *abuf = (int16_t *)malloc((size_t)aframes * 2 * sizeof(int16_t));
    for (uint32_t i = 0; i < aframes; ++i) {
        float l = 0.5f * sinf(2.0f * (float)M_PI * 440.0f * (float)i / 48000.0f);
        float r = 0.5f * sinf(2.0f * (float)M_PI * 1000.0f * (float)i / 48000.0f);
        abuf[2 * i + 0] = (int16_t)(l * 32767.0f);
        abuf[2 * i + 1] = (int16_t)(r * 32767.0f);
    }

    int64_t apts = 0;
    /* Stagger slow receivers: each round stalls one more slow receiver while the rest still drain,
     * pinning distinct packets in each slow receiver's 16-deep queue (> 64 total unique packets -> malloc fallback!) */
    for (int round = 0; round <= N_SLOW; ++round) {
        for (int k = 0; k < 20; ++k) {
            if ((k % 4) == 0) {
                oavx_video_frame_t vf = {.width = vw,
                                         .height = vh,
                                         .fourcc = OAVX_FOURCC_VIDEO_TYPE_BGRA,
                                         .planes = {vbuf},
                                         .strides = {vw * 4},
                                         .framerate = {30, 1},
                                         .pts_ns = (int64_t)(round * 20 + k) * 33333333LL};
                oavx_stream_send_video(tx, &vf);
            }
            oavx_audio_frame_t af = {.sample_rate = 48000,
                                     .channels = 2,
                                     .frames = aframes,
                                     .format = OAVX_AUDIO_FMT_S16_INTERLEAVED,
                                     .planes = {abuf},
                                     .pts_ns = apts};
            oavx_stream_send_audio(tx, &af);
            apts += 100000000LL; /* 100 ms */

            /* Keep non-stalled slow receivers draining so they pin distinct packets in later rounds */
            for (int s = round; s < N_SLOW; ++s) {
                drain_briefly(rx_slow[s], 10);
            }
            sleep_ms(5);
        }
    }

    oavx_telemetry_t telem;
    oavx_stream_get_telemetry(tx, &telem);
    printf("[*] Tx Telemetry: dropped_frames_total=%lld, total_wire_bytes=%llu\n",
           (long long)telem.dropped_frames_total, (unsigned long long)telem.total_wire_bytes);

    /* Close slow receivers while stalled (exercises avx_client_queue_drain + pooled & malloc packet release) */
    for (int s = 0; s < N_SLOW; ++s) {
        oavx_stream_close(rx_slow[s]);
    }

    /* Send 10 more audio frames after slow receivers disconnected to verify fast receiver is healthy */
    for (int k = 0; k < 10; ++k) {
        oavx_audio_frame_t af = {.sample_rate = 48000,
                                 .channels = 2,
                                 .frames = aframes,
                                 .format = OAVX_AUDIO_FMT_S16_INTERLEAVED,
                                 .planes = {abuf},
                                 .pts_ns = apts};
        oavx_stream_send_audio(tx, &af);
        apts += 100000000LL;
        sleep_ms(10);
    }

    sleep_ms(100);
    avx_mutex_lock(&fc.mu);
    fc.stop = 1;
    avx_mutex_unlock(&fc.mu);
    avx_thread_join(fast_th);
    avx_mutex_destroy(&fc.mu);

    printf("[+] FastRx received %d clean audio frames (video=%d), monotonic PTS=%lld ns\n", fc.audio_ok, fc.video_ok,
           (long long)fc.last_audio_pts);
    if (fc.audio_ok < 120 || telem.dropped_frames_total == 0) {
        fprintf(stderr, "[FAIL] Expected >=120 fast audio frames and >0 slow drops (got %d / %lld)\n", fc.audio_ok,
                (long long)telem.dropped_frames_total);
        return 1;
    }

    free(vbuf);
    free(abuf);
    oavx_stream_close(rx_fast);
    oavx_stream_close(tx);
    oavx_context_destroy(ctx);
    printf("[PASS] 1-to-N Fanout + Slow-Client audio_pool Overflow: PASSED\n");
    return 0;
}
