/*
 * SPDX-License-Identifier: AGPL-3.0-or-later WITH Classpath-exception-2.0
 * Copyright (c) 2026 Saif Mukhtar
 */

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include "openavx.h"
#include "avx_platform.h"

static void sleep_ms(int ms) {
    avx_sleep_ms((uint32_t)ms);
}

typedef struct {
    oavx_context_t *ctx;
    oavx_stream_t *tx;
    char endpoint[128];
    volatile bool stop;
} tsan_vid_ctx_t;

static void *tx_worker(void *arg) {
    tsan_vid_ctx_t *c = (tsan_vid_ctx_t *)arg;
    uint8_t *buf720 = (uint8_t *)calloc(1280 * 720 * 4, 1);
    for (int f = 0; f < 60 && !avx_atomic_load_bool(&c->stop); ++f) {
        uint32_t w = (f % 20 < 10) ? 640 : 1280;
        uint32_t h = (f % 20 < 10) ? 480 : 720;
        memset(buf720, (uint8_t)(f * 3), (size_t)w * h * 4);
        oavx_video_frame_t vf = {.width = w,
                                 .height = h,
                                 .fourcc = OAVX_FOURCC_VIDEO_TYPE_BGRA,
                                 .scan_type = OAVX_SCAN_PROGRESSIVE,
                                 .planes = {buf720},
                                 .strides = {w * 4},
                                 .framerate = {30, 1},
                                 .pts_ns = (uint64_t)(f + 1) * 33333333ULL};
        oavx_stream_send_video(c->tx, &vf);
        sleep_ms(25);
    }
    avx_atomic_store_bool(&c->stop, true);
    free(buf720);
    return NULL;
}

static void *ctrl_telem_worker(void *arg) {
    tsan_vid_ctx_t *c = (tsan_vid_ctx_t *)arg;
    int i = 0;
    while (!avx_atomic_load_bool(&c->stop)) {
        oavx_stream_set_video_quality(c->tx, (uint8_t)(60 + (i++ % 35)));
        oavx_telemetry_t t;
        oavx_stream_get_telemetry(c->tx, &t);
        sleep_ms(15);
    }
    return NULL;
}

static void *churn_rx_worker(void *arg) {
    tsan_vid_ctx_t *c = (tsan_vid_ctx_t *)arg;
    while (!avx_atomic_load_bool(&c->stop)) {
        oavx_stream_config_t rx_cfg = {.name = "ChurnRx",
                                       .endpoint = c->endpoint,
                                       .direction = OAVX_DIR_RECEIVE,
                                       .color_format = OAVX_COLOR_FORMAT_BGRX_BGRA,
                                       .bandwidth = OAVX_BANDWIDTH_HIGHEST,
                                       .clock_sync = false,
                                       .transport = OAVX_TRANSPORT_RUDP};
        oavx_stream_t *rx = oavx_stream_open(c->ctx, &rx_cfg);
        if (rx) {
            for (int k = 0; k < 10 && !avx_atomic_load_bool(&c->stop); ++k) {
                oavx_video_frame_t vf;
                memset(&vf, 0, sizeof(vf));
                if (oavx_stream_receive(rx, &vf, NULL, NULL, 20) == OAVX_FRAME_TYPE_VIDEO) {
                    oavx_stream_release_video(rx, &vf);
                }
            }
            oavx_stream_close(rx);
        }
        sleep_ms(30);
    }
    return NULL;
}

int main(void) {
    oavx_context_t *ctx = oavx_context_create();
    if (!ctx) return 1;

    oavx_stream_config_t tx_cfg = {
        .name = "TsanVidTx", .direction = OAVX_DIR_TRANSMIT, .clock_sync = false, .transport = OAVX_TRANSPORT_RUDP};
    oavx_stream_t *tx = oavx_stream_open(ctx, &tx_cfg);
    oavx_stream_set_video_compression(tx, OAVX_FOURCC_VIDEO_TYPE_SHQ2, 0);
    const oavx_endpoint_t *ep = oavx_stream_get_endpoint(tx);

    oavx_stream_config_t rx_cfg = {.name = "TsanFsRx",
                                   .endpoint = ep->address,
                                   .direction = OAVX_DIR_RECEIVE,
                                   .color_format = OAVX_COLOR_FORMAT_BGRX_BGRA,
                                   .bandwidth = OAVX_BANDWIDTH_HIGHEST,
                                   .clock_sync = false,
                                   .transport = OAVX_TRANSPORT_RUDP};
    oavx_stream_t *rx = oavx_stream_open(ctx, &rx_cfg);
    oavx_stream_get_connection_count(tx, 1000);
    oavx_framesync_t *fs = oavx_framesync_create(rx);

    tsan_vid_ctx_t sc = {.ctx = ctx, .tx = tx, .stop = false};
    snprintf(sc.endpoint, sizeof(sc.endpoint), "%s", ep->address);

    avx_thread_t th_tx, th_ctrl, th_churn;
    avx_thread_create(&th_tx, tx_worker, &sc);
    avx_thread_create(&th_ctrl, ctrl_telem_worker, &sc);
    avx_thread_create(&th_churn, churn_rx_worker, &sc);

    int fs_got = 0;
    while (!avx_atomic_load_bool(&sc.stop)) {
        oavx_video_frame_t vout;
        memset(&vout, 0, sizeof(vout));
        oavx_framesync_capture_video(fs, &vout, OAVX_SCAN_PROGRESSIVE);
        if (vout.width > 0 && vout.planes[0]) fs_got++;
        oavx_framesync_free_video(fs, &vout);
        sleep_ms(20);
    }

    avx_thread_join(th_tx);
    avx_thread_join(th_ctrl);
    avx_thread_join(th_churn);

    printf("TSAN_VIDEO_STRESS_DONE fs_got=%d\n", fs_got);

    oavx_framesync_destroy(fs);
    oavx_stream_close(rx);
    oavx_stream_close(tx);
    oavx_context_destroy(ctx);
    return 0;
}
