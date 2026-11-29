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

static void sleep_us(long us) {
    avx_sleep_ms((uint32_t)(us >= 1000 ? us / 1000 : 1));
}

typedef struct {
    oavx_context_t *ctx;
    oavx_stream_t *tx;
    const char *endpoint;
    avx_mutex_t mu;
    int stop;
} stress_ctx_t;

static int should_stop(stress_ctx_t *sc) {
    avx_mutex_lock(&sc->mu);
    int s = sc->stop;
    avx_mutex_unlock(&sc->mu);
    return s;
}

static void *audio_producer(void *arg) {
    stress_ctx_t *sc = (stress_ctx_t *)arg;
    const uint32_t frames = 960;
    float flt_buf[960 * 2];
    int16_t s16_buf[960 * 2];
    int32_t s32_buf[960 * 2];
    for (uint32_t i = 0; i < frames * 2; ++i) {
        flt_buf[i] = 0.25f;
        s16_buf[i] = 8192;
        s32_buf[i] = 1 << 29;
    }
    int iter = 0;
    while (!should_stop(sc)) {
        oavx_audio_frame_t af;
        memset(&af, 0, sizeof(af));
        af.sample_rate = 48000;
        af.channels = 2;
        af.frames = frames;
        af.pts_ns = (int64_t)iter * 20000000LL;
        int m = iter % 4;
        if (m == 0) {
            af.format = OAVX_AUDIO_FMT_FLT_INTERLEAVED;
            af.planes[0] = flt_buf;
        } else if (m == 1) {
            af.format = OAVX_AUDIO_FMT_S16_INTERLEAVED;
            af.planes[0] = s16_buf;
        } else if (m == 2) {
            af.format = OAVX_AUDIO_FMT_S32_INTERLEAVED;
            af.planes[0] = s32_buf;
        } else {
            af.format = OAVX_AUDIO_FMT_FLT_PLANAR;
            af.planes[0] = flt_buf;
            af.planes[1] = flt_buf + frames;
        }
        oavx_stream_send_audio(sc->tx, &af);
        iter++;
        if ((iter & 31) == 0) sleep_us(200);
    }
    return NULL;
}

static void *video_producer(void *arg) {
    stress_ctx_t *sc = (stress_ctx_t *)arg;
    const uint32_t w = 640, h = 360;
    uint8_t *bgra = (uint8_t *)calloc((size_t)w * h * 4, 1);
    int iter = 0;
    while (!should_stop(sc)) {
        oavx_video_frame_t vf;
        memset(&vf, 0, sizeof(vf));
        vf.width = w;
        vf.height = h;
        vf.fourcc = OAVX_FOURCC_VIDEO_TYPE_BGRA;
        vf.planes[0] = bgra;
        vf.strides[0] = w * 4;
        vf.framerate.num = 30000;
        vf.framerate.den = 1001;
        vf.pts_ns = (int64_t)iter * 33333333LL;
        oavx_stream_send_video(sc->tx, &vf);
        iter++;
        sleep_us(1000);
    }
    free(bgra);
    return NULL;
}

static void *comp_toggler(void *arg) {
    stress_ctx_t *sc = (stress_ctx_t *)arg;
    int iter = 0;
    while (!should_stop(sc)) {
        oavx_audio_compression_mode_e mode = (oavx_audio_compression_mode_e)(iter % 3);
        oavx_stream_set_audio_compression(sc->tx, mode, 128);
        iter++;
        sleep_us(3000);
    }
    return NULL;
}

static void *client_churner(void *arg) {
    stress_ctx_t *sc = (stress_ctx_t *)arg;
    while (!should_stop(sc)) {
        oavx_stream_config_t rx_cfg = {.name = "TSanChurnRx",
                                       .endpoint = sc->endpoint,
                                       .direction = OAVX_DIR_RECEIVE,
                                       .bandwidth = OAVX_BANDWIDTH_HIGHEST,
                                       .clock_sync = false};
        oavx_stream_t *rx = oavx_stream_open(sc->ctx, &rx_cfg);
        if (rx) {
            for (int r = 0; r < 10 && !should_stop(sc); ++r) {
                oavx_video_frame_t vf;
                oavx_audio_frame_t af;
                memset(&vf, 0, sizeof(vf));
                memset(&af, 0, sizeof(af));
                oavx_frame_type_t ft = oavx_stream_receive(rx, &vf, &af, NULL, 5);
                if (ft == OAVX_FRAME_TYPE_VIDEO)
                    oavx_stream_release_video(rx, &vf);
                else if (ft == OAVX_FRAME_TYPE_AUDIO)
                    oavx_stream_release_audio(rx, &af);
            }
            oavx_stream_close(rx);
        }
        sleep_us(1000);
    }
    return NULL;
}

int main(void) {
    oavx_context_t *ctx = oavx_context_create();
    if (!ctx) return 1;

    oavx_stream_config_t tx_cfg = {.name = "TSanStressTx", .direction = OAVX_DIR_TRANSMIT, .clock_sync = false};
    oavx_stream_t *tx = oavx_stream_open(ctx, &tx_cfg);
    if (!tx) return 1;

    const oavx_endpoint_t *ep = oavx_stream_get_endpoint(tx);
    stress_ctx_t sc = {.ctx = ctx, .tx = tx, .endpoint = ep->address, .stop = 0};
    avx_mutex_init(&sc.mu);

    avx_thread_t th_aud, th_vid, th_cmp, th_rx1, th_rx2;
    avx_thread_create(&th_aud, audio_producer, &sc);
    avx_thread_create(&th_vid, video_producer, &sc);
    avx_thread_create(&th_cmp, comp_toggler, &sc);
    avx_thread_create(&th_rx1, client_churner, &sc);
    avx_thread_create(&th_rx2, client_churner, &sc);

    avx_sleep_ms(3000);
    avx_mutex_lock(&sc.mu);
    sc.stop = 1;
    avx_mutex_unlock(&sc.mu);

    avx_thread_join(th_aud);
    avx_thread_join(th_vid);
    avx_thread_join(th_cmp);
    avx_thread_join(th_rx1);
    avx_thread_join(th_rx2);
    avx_mutex_destroy(&sc.mu);

    oavx_stream_close(tx);
    oavx_context_destroy(ctx);
    printf("TSan stress completed\n");
    return 0;
}
