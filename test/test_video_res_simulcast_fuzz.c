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

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

static void sleep_ms(int ms) {
    avx_sleep_ms((uint32_t)ms);
}

static size_t fmt_bytes(uint32_t fourcc, uint32_t w, uint32_t h) {
    if (fourcc == OAVX_FOURCC_VIDEO_TYPE_UYVY) return (size_t)w * h * 2;
    if (fourcc == OAVX_FOURCC_VIDEO_TYPE_P216) return (size_t)w * h * 4;
    return (size_t)w * h * 4; /* BGRA */
}

static size_t fmt_stride(uint32_t fourcc, uint32_t w) {
    if (fourcc == OAVX_FOURCC_VIDEO_TYPE_UYVY) return (size_t)w * 2;
    if (fourcc == OAVX_FOURCC_VIDEO_TYPE_P216) return (size_t)w * 2;
    return (size_t)w * 4;
}

static void test_dynamic_res_switching(oavx_context_t *ctx) {
    printf("=== 1. Mid-Stream Dynamic Resolution & Format Switching ===\n");
    const struct {
        const char *label;
        uint32_t codec;
        oavx_transport_e transport;
        bool use_framesync;
    } pipelines[5] = {{"TCP_RAW", 0, OAVX_TRANSPORT_TCP, false},
                      {"TCP_SHQ2", OAVX_FOURCC_VIDEO_TYPE_SHQ2, OAVX_TRANSPORT_TCP, false},
                      {"TCP_H264", OAVX_FOURCC_VIDEO_TYPE_H264, OAVX_TRANSPORT_TCP, false},
                      {"TCP_HEVC", OAVX_FOURCC_VIDEO_TYPE_HEVC, OAVX_TRANSPORT_TCP, false},
                      {"RUDP_FRAMESYNC", OAVX_FOURCC_VIDEO_TYPE_H264, OAVX_TRANSPORT_RUDP, true}};

    const struct {
        uint32_t w, h;
        oavx_fourcc_video_type_e fourcc;
    } stages[4] = {{640, 480, OAVX_FOURCC_VIDEO_TYPE_BGRA},
                   {1920, 1080, OAVX_FOURCC_VIDEO_TYPE_UYVY},
                   {1280, 720, OAVX_FOURCC_VIDEO_TYPE_P216},
                   {1920, 1080, OAVX_FOURCC_VIDEO_TYPE_BGRA}};

    for (int pi = 0; pi < 5; ++pi) {
        oavx_stream_config_t tx_cfg = {.name = pipelines[pi].label,
                                       .direction = OAVX_DIR_TRANSMIT,
                                       .clock_sync = false,
                                       .transport = pipelines[pi].transport,
                                       .keyframe_interval = 5};
        oavx_stream_t *tx = oavx_stream_open(ctx, &tx_cfg);
        if (pipelines[pi].codec != 0) {
            oavx_stream_set_video_compression(tx, pipelines[pi].codec, 6000);
        }
        const oavx_endpoint_t *ep = oavx_stream_get_endpoint(tx);

        oavx_stream_config_t rx_cfg = {.name = "DynRx",
                                       .endpoint = ep->address,
                                       .direction = OAVX_DIR_RECEIVE,
                                       .color_format = OAVX_COLOR_FORMAT_BGRX_BGRA,
                                       .bandwidth = OAVX_BANDWIDTH_HIGHEST,
                                       .clock_sync = false,
                                       .transport = pipelines[pi].transport};
        oavx_stream_t *rx = oavx_stream_open(ctx, &rx_cfg);
        oavx_stream_get_connection_count(tx, 1000);
        oavx_framesync_t *fs = pipelines[pi].use_framesync ? oavx_framesync_create(rx) : NULL;

        int matched_stages = 0;
        uint64_t pts = 1;
        for (int si = 0; si < 4; ++si) {
            uint32_t w = stages[si].w, h = stages[si].h;
            oavx_fourcc_video_type_e fcc = stages[si].fourcc;
            size_t sz = fmt_bytes(fcc, w, h);
            uint8_t *buf = (uint8_t *)malloc(sz);
            memset(buf, (uint8_t)(0x30 + si * 0x20), sz);

            oavx_video_frame_t vf = {
                .width = w,
                .height = h,
                .fourcc = fcc,
                .scan_type = OAVX_SCAN_PROGRESSIVE,
                .planes = {buf, (fcc == OAVX_FOURCC_VIDEO_TYPE_P216) ? (buf + (size_t)w * h * 2) : NULL},
                .strides = {fmt_stride(fcc, w), (fcc == OAVX_FOURCC_VIDEO_TYPE_P216) ? (size_t)w * 2 : 0},
                .framerate = {30, 1},
                .pts_ns = 0};

            bool stage_ok = false;
            for (int f = 0; f < 10; ++f) {
                vf.pts_ns = (pts++) * 33333333ULL;
                oavx_stream_send_video(tx, &vf);
                if (fs) {
                    sleep_ms(20);
                    oavx_video_frame_t out;
                    memset(&out, 0, sizeof(out));
                    oavx_framesync_capture_video(fs, &out, OAVX_SCAN_PROGRESSIVE);
                    if (out.width == w && out.height == h && out.planes[0]) stage_ok = true;
                    oavx_framesync_free_video(fs, &out);
                } else {
                    oavx_video_frame_t out;
                    memset(&out, 0, sizeof(out));
                    if (oavx_stream_receive(rx, &out, NULL, NULL, 200) == OAVX_FRAME_TYPE_VIDEO) {
                        if (out.width == w && out.height == h && out.planes[0]) stage_ok = true;
                        oavx_stream_release_video(rx, &out);
                    }
                }
                if (stage_ok && f >= 2) break;
            }
            if (stage_ok) matched_stages++;
            free(buf);
        }
        printf("  %-16s | stages_matched=%d/4 (640x480->1080p->720p->1080p)\n", pipelines[pi].label, matched_stages);

        if (fs) oavx_framesync_destroy(fs);
        oavx_stream_close(rx);
        oavx_stream_close(tx);
    }
}

static void test_multiclient_simulcast(oavx_context_t *ctx) {
    printf("\n=== 2. Multi-Client Mixed Bandwidth Fan-Out ===\n");
    oavx_stream_config_t tx_cfg = {
        .name = "MultiTx", .direction = OAVX_DIR_TRANSMIT, .clock_sync = false, .transport = OAVX_TRANSPORT_TCP};
    oavx_stream_t *tx = oavx_stream_open(ctx, &tx_cfg);
    oavx_stream_set_video_compression(tx, OAVX_FOURCC_VIDEO_TYPE_H264, 4000);
    oavx_stream_set_audio_compression(tx, OAVX_AUDIO_COMPRESSION_MANUAL, 128);
    const oavx_endpoint_t *ep = oavx_stream_get_endpoint(tx);

    oavx_stream_config_t rx_hi_cfg = {.name = "RxHigh",
                                      .endpoint = ep->address,
                                      .direction = OAVX_DIR_RECEIVE,
                                      .color_format = OAVX_COLOR_FORMAT_BGRX_BGRA,
                                      .bandwidth = OAVX_BANDWIDTH_HIGHEST,
                                      .clock_sync = false,
                                      .transport = OAVX_TRANSPORT_TCP};
    oavx_stream_config_t rx_lo_cfg = {.name = "RxLow",
                                      .endpoint = ep->address,
                                      .direction = OAVX_DIR_RECEIVE,
                                      .color_format = OAVX_COLOR_FORMAT_BGRX_BGRA,
                                      .bandwidth = OAVX_BANDWIDTH_LOWEST,
                                      .clock_sync = false,
                                      .transport = OAVX_TRANSPORT_TCP};
    oavx_stream_config_t rx_au_cfg = {.name = "RxAudio",
                                      .endpoint = ep->address,
                                      .direction = OAVX_DIR_RECEIVE,
                                      .bandwidth = OAVX_BANDWIDTH_AUDIO_ONLY,
                                      .clock_sync = false,
                                      .transport = OAVX_TRANSPORT_TCP};

    oavx_stream_t *rx_hi = oavx_stream_open(ctx, &rx_hi_cfg);
    oavx_stream_t *rx_lo = oavx_stream_open(ctx, &rx_lo_cfg);
    oavx_stream_t *rx_au = oavx_stream_open(ctx, &rx_au_cfg);
    oavx_stream_get_connection_count(tx, 1000);

    const uint32_t w = 1280, h = 720;
    uint8_t *bgra = (uint8_t *)calloc((size_t)w * h * 4, 1);
    float *aud = (float *)calloc(960 * 2, sizeof(float));

    int hi_v = 0, hi_a = 0, lo_v = 0, lo_a = 0, au_v = 0, au_a = 0;

    for (int f = 0; f < 30; ++f) {
        memset(bgra, (uint8_t)(f * 7), (size_t)w * h * 4);
        oavx_video_frame_t vf = {.width = w,
                                 .height = h,
                                 .fourcc = OAVX_FOURCC_VIDEO_TYPE_BGRA,
                                 .scan_type = OAVX_SCAN_PROGRESSIVE,
                                 .planes = {bgra},
                                 .strides = {w * 4},
                                 .framerate = {30, 1},
                                 .pts_ns = (uint64_t)(f + 1) * 33333333ULL};
        oavx_audio_frame_t af = {.sample_rate = 48000,
                                 .channels = 2,
                                 .frames = 960,
                                 .format = OAVX_AUDIO_FMT_FLT_PLANAR,
                                 .planes = {aud, aud + 960},
                                 .pts_ns = (uint64_t)(f + 1) * 20000000ULL};
        oavx_stream_send_video(tx, &vf);
        oavx_stream_send_audio(tx, &af);

        /* Mid-stream disconnect RxLow at f=15 and reconnect */
        if (f == 15) {
            oavx_stream_close(rx_lo);
            rx_lo = oavx_stream_open(ctx, &rx_lo_cfg);
        }

        oavx_video_frame_t vout;
        oavx_audio_frame_t aout;
        for (int p = 0; p < 3; ++p) {
            oavx_frame_type_t ft;
            if ((ft = oavx_stream_receive(rx_hi, &vout, &aout, NULL, 10)) == OAVX_FRAME_TYPE_VIDEO) {
                hi_v++;
                oavx_stream_release_video(rx_hi, &vout);
            } else if (ft == OAVX_FRAME_TYPE_AUDIO) {
                hi_a++;
                oavx_stream_release_audio(rx_hi, &aout);
            }
            if ((ft = oavx_stream_receive(rx_lo, &vout, &aout, NULL, 10)) == OAVX_FRAME_TYPE_VIDEO) {
                lo_v++;
                oavx_stream_release_video(rx_lo, &vout);
            } else if (ft == OAVX_FRAME_TYPE_AUDIO) {
                lo_a++;
                oavx_stream_release_audio(rx_lo, &aout);
            }
            if ((ft = oavx_stream_receive(rx_au, &vout, &aout, NULL, 10)) == OAVX_FRAME_TYPE_VIDEO) {
                au_v++;
                oavx_stream_release_video(rx_au, &vout);
            } else if (ft == OAVX_FRAME_TYPE_AUDIO) {
                au_a++;
                oavx_stream_release_audio(rx_au, &aout);
            }
        }
        sleep_ms(20);
    }

    printf("  RxHigh (HIGHEST)    | video=%2d audio=%2d\n", hi_v, hi_a);
    printf("  RxLow  (LOWEST+rec) | video=%2d audio=%2d\n", lo_v, lo_a);
    printf("  RxAudio (AUD_ONLY)  | video=%2d audio=%2d\n", au_v, au_a);

    free(bgra);
    free(aud);
    oavx_stream_close(rx_hi);
    oavx_stream_close(rx_lo);
    oavx_stream_close(rx_au);
    oavx_stream_close(tx);
}

static void send_all_fd(avx_socket_t fd, const void *buf, size_t len) {
    const char *p = (const char *)buf;
    size_t sent = 0;
    while (sent < len) {
        int n = (int)send(fd, p + sent, (int)(len - sent), MSG_NOSIGNAL);
        if (n <= 0) break;
        sent += (size_t)n;
    }
}

static void test_malformed_video_wire(oavx_context_t *ctx) {
    printf("\n=== 3. Malformed AVXV / SHQ2 / H264 Wire Fuzzing (Live RX) ===\n");
    avx_socket_t lfd = socket(AF_INET, SOCK_STREAM, 0);
    int opt = 1;
    setsockopt(lfd, SOL_SOCKET, SO_REUSEADDR, (const char *)&opt, sizeof(opt));
    struct sockaddr_in addr = {.sin_family = AF_INET, .sin_port = 0};
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    bind(lfd, (struct sockaddr *)&addr, sizeof(addr));
    listen(lfd, 2);

    avx_socklen_t alen = sizeof(addr);
    getsockname(lfd, (struct sockaddr *)&addr, &alen);
    char ep[64];
    snprintf(ep, sizeof(ep), "127.0.0.1:%u", (unsigned)ntohs(addr.sin_port));

    oavx_stream_config_t rx_cfg = {.name = "FuzzRx",
                                   .endpoint = ep,
                                   .direction = OAVX_DIR_RECEIVE,
                                   .color_format = OAVX_COLOR_FORMAT_BGRX_BGRA,
                                   .bandwidth = OAVX_BANDWIDTH_HIGHEST,
                                   .clock_sync = false,
                                   .transport = OAVX_TRANSPORT_TCP};
    oavx_stream_t *rx = oavx_stream_open(ctx, &rx_cfg);

    avx_socket_t cfd = accept(lfd, NULL, NULL);
    /* Complete basic AVXH or wait slightly then inject malformed AVXV packets */
    sleep_ms(30);

    /* 1. Oversized integer-overflow AVXV header (65535 x 65535, payload=16) */
    uint8_t pkt1[64] = {0};
    uint32_t magic = 0x56585641; /* 'AVXV' */
    uint32_t big_dim = 65535;
    uint32_t fcc_bgra = OAVX_FOURCC_VIDEO_TYPE_BGRA;
    uint32_t pay_len = 16;
    memcpy(pkt1 + 0, &magic, 4);
    memcpy(pkt1 + 4, &big_dim, 4);
    memcpy(pkt1 + 8, &big_dim, 4);
    memcpy(pkt1 + 12, &fcc_bgra, 4);
    memcpy(pkt1 + 32, &pay_len, 4);
    send_all_fd(cfd, pkt1, sizeof(pkt1));

    /* 2. Garbage SHQ2 payload claiming 640x480 */
    uint8_t pkt2[128];
    memset(pkt2, 0xAA, sizeof(pkt2));
    uint32_t w = 640, h = 480, fcc_shq2 = OAVX_FOURCC_VIDEO_TYPE_SHQ2, p2_len = 64;
    memcpy(pkt2 + 0, &magic, 4);
    memcpy(pkt2 + 4, &w, 4);
    memcpy(pkt2 + 8, &h, 4);
    memcpy(pkt2 + 12, &fcc_shq2, 4);
    memcpy(pkt2 + 32, &p2_len, 4);
    send_all_fd(cfd, pkt2, 40 + p2_len);

    /* 3. Random garbage H264 payload */
    uint32_t fcc_h264 = OAVX_FOURCC_VIDEO_TYPE_H264;
    memcpy(pkt2 + 12, &fcc_h264, 4);
    send_all_fd(cfd, pkt2, 40 + p2_len);

    /* Drain receiver without crashing */
    for (int i = 0; i < 10; ++i) {
        oavx_video_frame_t vout;
        memset(&vout, 0, sizeof(vout));
        if (oavx_stream_receive(rx, &vout, NULL, NULL, 20) == OAVX_FRAME_TYPE_VIDEO) {
            oavx_stream_release_video(rx, &vout);
        }
    }
    printf("  malformed_avxv_shq_h264 | survived_without_crash=YES\n");

    avx_socket_close(cfd);
    avx_socket_close(lfd);
    oavx_stream_close(rx);
}

int main(void) {
    avx_platform_sockets_init();
    oavx_context_t *ctx = oavx_context_create();
    if (!ctx) {
        avx_platform_sockets_cleanup();
        return 1;
    }

    test_dynamic_res_switching(ctx);
    test_multiclient_simulcast(ctx);
    test_malformed_video_wire(ctx);

    oavx_context_destroy(ctx);
    avx_platform_sockets_cleanup();
    return 0;
}
