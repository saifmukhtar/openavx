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

static int64_t now_ns(void) {
    return (int64_t)avx_time_ns();
}

static void sleep_until_ns(int64_t target_ns) {
    int64_t rem_ms = (target_ns - (int64_t)avx_time_ns()) / 1000000LL;
    if (rem_ms > 0) {
        avx_sleep_ms((uint32_t)rem_ms);
    }
}

typedef struct {
    oavx_stream_t *tx;
    double fps;
    int total_frames;
    uint32_t codec;
    bool send_audio;
    volatile bool stop;
} tx_job_t;

static void *video_tx_thread(void *arg) {
    tx_job_t *j = (tx_job_t *)arg;
    const uint32_t w = 320, h = 240;
    uint8_t *bgra = (uint8_t *)calloc((size_t)w * h * 4, 1);
    float *aud = (float *)calloc(960 * 2, sizeof(float));

    int64_t start_ns = now_ns();
    int64_t v_period_ns = (int64_t)(1e9 / j->fps);
    int64_t a_period_ns = 20000000LL; /* 20 ms @ 48 kHz */
    int a_idx = 0;

    for (int f = 0; f < j->total_frames && !avx_atomic_load_bool(&j->stop); ++f) {
        int64_t target = start_ns + (int64_t)f * v_period_ns;
        sleep_until_ns(target);

        /* Stamp frame index into pixel[0..3] and pts_ns */
        uint8_t tag = (uint8_t)(f & 0xFF);
        memset(bgra, tag, (size_t)w * h * 4);
        memcpy(bgra, &f, sizeof(f));

        oavx_video_frame_t vf = {.width = w,
                                 .height = h,
                                 .fourcc = OAVX_FOURCC_VIDEO_TYPE_BGRA,
                                 .scan_type = OAVX_SCAN_PROGRESSIVE,
                                 .planes = {bgra},
                                 .strides = {w * 4},
                                 .framerate = {(uint32_t)(j->fps * 1000.0 + 0.5), 1000},
                                 .pts_ns = (int64_t)(f + 1) * v_period_ns};
        oavx_stream_send_video(j->tx, &vf);

        if (j->send_audio) {
            /* Send audio frames up to current video time */
            while ((int64_t)a_idx * a_period_ns <= (int64_t)f * v_period_ns) {
                for (int i = 0; i < 960; ++i) {
                    /* Encode clap impulse at every 50th audio frame (1.0 s) */
                    float v = ((a_idx % 50 == 0) && i == 0)
                                  ? 0.9f
                                  : 0.05f * sinf(2.0f * 3.14159265f * 440.0f * (float)i / 48000.0f);
                    aud[i] = v;
                    aud[960 + i] = v;
                }
                oavx_audio_frame_t af = {.sample_rate = 48000,
                                         .channels = 2,
                                         .frames = 960,
                                         .format = OAVX_AUDIO_FMT_FLT_PLANAR,
                                         .planes = {aud, aud + 960},
                                         .pts_ns = (int64_t)(a_idx + 1) * a_period_ns};
                oavx_stream_send_audio(j->tx, &af);
                a_idx++;
            }
        }
    }

    free(bgra);
    free(aud);
    return NULL;
}

static void run_cadence_test(oavx_context_t *ctx, const char *label, double tx_fps, double rx_fps, int tx_frames,
                             int rx_pulls, oavx_transport_e transport, uint32_t codec) {
    oavx_stream_config_t tx_cfg = {
        .name = label, .direction = OAVX_DIR_TRANSMIT, .clock_sync = false, .transport = transport};
    oavx_stream_t *tx = oavx_stream_open(ctx, &tx_cfg);
    if (codec != 0) oavx_stream_set_video_compression(tx, codec, 4000);

    const oavx_endpoint_t *ep = oavx_stream_get_endpoint(tx);
    oavx_stream_config_t rx_cfg = {.name = "FsCadRx",
                                   .endpoint = ep->address,
                                   .direction = OAVX_DIR_RECEIVE,
                                   .color_format = OAVX_COLOR_FORMAT_BGRX_BGRA,
                                   .bandwidth = OAVX_BANDWIDTH_HIGHEST,
                                   .clock_sync = false,
                                   .transport = transport};
    oavx_stream_t *rx = oavx_stream_open(ctx, &rx_cfg);
    oavx_stream_get_connection_count(tx, 1000);
    oavx_framesync_t *fs = oavx_framesync_create(rx);

    tx_job_t job = {
        .tx = tx, .fps = tx_fps, .total_frames = tx_frames, .codec = codec, .send_audio = false, .stop = false};
    avx_thread_t th;
    avx_thread_create(&th, video_tx_thread, &job);

    /* Wait ~40 ms so initial frame arrives */
    int64_t rx_period_ns = (int64_t)(1e9 / rx_fps);
    int64_t start_ns = now_ns() + 40000000LL;

    int got_frames = 0, repeats = 0, drops = 0, ooo = 0;
    int cur_run = 0, max_repeat_run = 0;
    int64_t prev_pts = -1;

    for (int p = 0; p < rx_pulls; ++p) {
        sleep_until_ns(start_ns + (int64_t)p * rx_period_ns);
        oavx_video_frame_t out;
        memset(&out, 0, sizeof(out));
        oavx_framesync_capture_video(fs, &out, OAVX_SCAN_PROGRESSIVE);
        if (out.width > 0 && out.planes[0]) {
            got_frames++;
            if (prev_pts >= 0) {
                if (out.pts_ns == prev_pts) {
                    repeats++;
                    cur_run++;
                    if (cur_run > max_repeat_run) max_repeat_run = cur_run;
                } else if (out.pts_ns < prev_pts) {
                    ooo++;
                    cur_run = 0;
                } else {
                    int64_t tx_period_ns = (int64_t)(1e9 / tx_fps);
                    int64_t step = (out.pts_ns - prev_pts + tx_period_ns / 2) / tx_period_ns;
                    if (step > 1) drops += (int)(step - 1);
                    cur_run = 0;
                }
            }
            prev_pts = out.pts_ns;
        }
        oavx_framesync_free_video(fs, &out);
    }

    avx_atomic_store_bool(&job.stop, true);
    avx_thread_join(th);

    printf("  %-26s | pulls=%3d got=%3d | repeats=%3d (max_run=%2d) | skips=%3d | ooo=%d\n", label, rx_pulls,
           got_frames, repeats, max_repeat_run, drops, ooo);

    oavx_framesync_destroy(fs);
    oavx_stream_close(rx);
    oavx_stream_close(tx);
}

static void run_av_sync_test(oavx_context_t *ctx, const char *label, oavx_transport_e transport, int duration_sec) {
    oavx_stream_config_t tx_cfg = {
        .name = label, .direction = OAVX_DIR_TRANSMIT, .clock_sync = false, .transport = transport};
    oavx_stream_t *tx = oavx_stream_open(ctx, &tx_cfg);
    oavx_stream_set_audio_compression(tx, OAVX_AUDIO_COMPRESSION_MANUAL, 128);

    const oavx_endpoint_t *ep = oavx_stream_get_endpoint(tx);
    oavx_stream_config_t rx_cfg = {.name = "AvSyncRx",
                                   .endpoint = ep->address,
                                   .direction = OAVX_DIR_RECEIVE,
                                   .color_format = OAVX_COLOR_FORMAT_BGRX_BGRA,
                                   .bandwidth = OAVX_BANDWIDTH_HIGHEST,
                                   .clock_sync = false,
                                   .transport = transport};
    oavx_stream_t *rx = oavx_stream_open(ctx, &rx_cfg);
    oavx_stream_get_connection_count(tx, 1000);
    oavx_framesync_t *fs = oavx_framesync_create(rx);

    const int fps = 50; /* 20 ms per frame, aligned with 20 ms (960 @ 48kHz) audio */
    const int total_frames = duration_sec * fps;
    tx_job_t job = {.tx = tx, .fps = 50.0, .total_frames = total_frames, .codec = 0, .send_audio = true, .stop = false};
    avx_thread_t th;
    avx_thread_create(&th, video_tx_thread, &job);

    int64_t period_ns = 20000000LL;
    int64_t start_ns = now_ns() + 60000000LL; /* 60 ms start cushion */

    double q_depth_start = 0.0, q_depth_mid = 0.0, q_depth_end = 0.0;
    int start_cnt = 0, mid_cnt = 0, end_cnt = 0;
    int64_t last_v_pts = 0;
    int v_repeats = 0;

    for (int p = 0; p < total_frames - 4; ++p) {
        sleep_until_ns(start_ns + (int64_t)p * period_ns);

        oavx_video_frame_t vout;
        oavx_audio_frame_t aout;
        memset(&vout, 0, sizeof(vout));
        memset(&aout, 0, sizeof(aout));

        oavx_framesync_capture_video(fs, &vout, OAVX_SCAN_PROGRESSIVE);
        oavx_framesync_capture_audio(fs, &aout, 48000, 2, 960);

        int q_samples = oavx_framesync_audio_queue_depth(fs);
        double q_ms = (double)q_samples * 1000.0 / 48000.0;

        if (vout.pts_ns > 0 && vout.pts_ns == last_v_pts) v_repeats++;
        if (vout.pts_ns > 0) last_v_pts = vout.pts_ns;

        if (p >= 25 && p < 50) {
            q_depth_start += q_ms;
            start_cnt++;
        }
        if (p >= total_frames / 2 - 12 && p < total_frames / 2 + 13) {
            q_depth_mid += q_ms;
            mid_cnt++;
        }
        if (p >= total_frames - 35 && p < total_frames - 10) {
            q_depth_end += q_ms;
            end_cnt++;
        }

        oavx_framesync_free_video(fs, &vout);
        oavx_framesync_free_audio(fs, &aout);
    }

    avx_atomic_store_bool(&job.stop, true);
    avx_thread_join(th);

    double s_ms = start_cnt ? q_depth_start / start_cnt : 0.0;
    double m_ms = mid_cnt ? q_depth_mid / mid_cnt : 0.0;
    double e_ms = end_cnt ? q_depth_end / end_cnt : 0.0;
    printf("  %-26s | dur=%2ds | audio_q(start/mid/end)=%.1f / %.1f / %.1f ms | drift=%+.1f ms | v_rep=%d\n", label,
           duration_sec, s_ms, m_ms, e_ms, e_ms - s_ms, v_repeats);

    oavx_framesync_destroy(fs);
    oavx_stream_close(rx);
    oavx_stream_close(tx);
}

int main(int argc, char **argv) {
    const char *mode = (argc > 1) ? argv[1] : "baseline";
    oavx_context_t *ctx = oavx_context_create();
    if (!ctx) return 1;

    printf("=== 1. Video Framesync Cadence (%s) ===\n", mode);
    run_cadence_test(ctx, "TCP_RAW_30_to_60fps", 30.0, 60.0, 60, 115, OAVX_TRANSPORT_TCP, 0);
    run_cadence_test(ctx, "TCP_RAW_60_to_30fps", 60.0, 30.0, 120, 58, OAVX_TRANSPORT_TCP, 0);
    run_cadence_test(ctx, "TCP_RAW_59.94_to_60fps", 60000.0 / 1001.0, 60.0, 120, 115, OAVX_TRANSPORT_TCP, 0);
    run_cadence_test(ctx, "TCP_H264_30_to_30fps", 30.0, 30.0, 60, 58, OAVX_TRANSPORT_TCP, OAVX_FOURCC_VIDEO_TYPE_H264);
    run_cadence_test(ctx, "RUDP_H264_30_to_30fps", 30.0, 30.0, 60, 58, OAVX_TRANSPORT_RUDP,
                     OAVX_FOURCC_VIDEO_TYPE_H264);

    printf("\n=== 2. A/V Lip-Sync Cushion & Drift (%s) ===\n", mode);
    run_av_sync_test(ctx, "TCP_AV_50fps_8s", OAVX_TRANSPORT_TCP, 8);
    run_av_sync_test(ctx, "RUDP_AV_50fps_8s", OAVX_TRANSPORT_RUDP, 8);

    oavx_context_destroy(ctx);
    return 0;
}
