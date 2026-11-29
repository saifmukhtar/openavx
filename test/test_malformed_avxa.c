/*
 * SPDX-License-Identifier: AGPL-3.0-or-later WITH Classpath-exception-2.0
 * Copyright (c) 2026 Saif Mukhtar
 */

#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include "openavx.h"
#include "avx_platform.h"

#define MAGIC_AVXA 0x41585641U

#pragma pack(push, 1)
typedef struct {
    uint32_t magic;
    int32_t sample_rate;
    int32_t channels;
    int32_t samples;
    int64_t timecode;
    uint32_t payload_len;
} rogue_avxa_pkt_t;
#pragma pack(pop)

static void send_all_fd(avx_socket_t fd, const void *buf, size_t len) {
    const char *p = (const char *)buf;
    while (len > 0) {
        int n = (int)send(fd, p, (int)len, 0);
        if (n <= 0) break;
        p += n;
        len -= (size_t)n;
    }
}

typedef struct {
    avx_socket_t listen_fd;
    uint16_t port;
} server_ctx_t;

static void *rogue_server(void *arg) {
    server_ctx_t *sc = (server_ctx_t *)arg;
    avx_socket_t cfd = accept(sc->listen_fd, NULL, NULL);
    if (cfd == AVX_INVALID_SOCKET) return NULL;

    char xml[128];
    int xlen = snprintf(xml, sizeof(xml), "<openavx name=\"RogueTx\" port=\"%u\" version=\"0.2.2\"/>", sc->port);
    uint32_t ulen = (uint32_t)xlen;
    send_all_fd(cfd, &ulen, sizeof(ulen));
    send_all_fd(cfd, xml, (size_t)xlen);

    /* Case 1: channels = 64 (> OAVX_MAX_AUDIO_CHANNELS == 32) */
    {
        rogue_avxa_pkt_t hdr = {MAGIC_AVXA, 48000, 64, 4, 1000, 64U * 4U * 4U};
        float payload[64 * 4];
        memset(payload, 0, sizeof(payload));
        send_all_fd(cfd, &hdr, sizeof(hdr));
        send_all_fd(cfd, payload, sizeof(payload));
    }

    /* Case 2: sample_rate = -1 (unvalidated) */
    {
        rogue_avxa_pkt_t hdr = {MAGIC_AVXA, -1, 2, 4, 2000, 2U * 4U * 4U};
        float payload[2 * 4];
        memset(payload, 0, sizeof(payload));
        send_all_fd(cfd, &hdr, sizeof(hdr));
        send_all_fd(cfd, payload, sizeof(payload));
    }

    /* Case 3: samples = 0, payload_len = 0 (realloc(..., 0)) */
    {
        rogue_avxa_pkt_t hdr = {MAGIC_AVXA, 48000, 2, 0, 3000, 0};
        send_all_fd(cfd, &hdr, sizeof(hdr));
    }

    avx_sleep_ms(1000);
    avx_socket_close(cfd);
    return NULL;
}

int main(void) {
    avx_platform_sockets_init();
    avx_socket_t lfd = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    sa.sin_port = 0;
    if (bind(lfd, (struct sockaddr *)&sa, sizeof(sa)) != 0) {
        perror("bind");
        return 1;
    }
    avx_socklen_t slen = sizeof(sa);
    getsockname(lfd, (struct sockaddr *)&sa, &slen);
    listen(lfd, 1);

    server_ctx_t sc = {.listen_fd = lfd, .port = ntohs(sa.sin_port)};
    avx_thread_t th;
    avx_thread_create(&th, rogue_server, &sc);

    char ep[64];
    snprintf(ep, sizeof(ep), "127.0.0.1:%u", sc.port);

    oavx_context_t *ctx = oavx_context_create();
    oavx_stream_config_t rx_cfg = {.name = "MalformedAvxaRx",
                                   .endpoint = ep,
                                   .direction = OAVX_DIR_RECEIVE,
                                   .bandwidth = OAVX_BANDWIDTH_HIGHEST,
                                   .clock_sync = false};
    oavx_stream_t *rx = oavx_stream_open(ctx, &rx_cfg);

    for (int i = 1; i <= 3; ++i) {
        oavx_audio_frame_t ain;
        memset(&ain, 0, sizeof(ain));
        oavx_frame_type_t ft = oavx_stream_receive(rx, NULL, &ain, NULL, 500);
        printf("Packet %d -> ft=%d, channels=%u, sample_rate=%u, frames=%u, planes[0]=%p, planes[31]=%p\n", i, (int)ft,
               ain.channels, ain.sample_rate, ain.frames, ain.planes[0], ain.planes[31]);
        if (ft == OAVX_FRAME_TYPE_AUDIO) {
            oavx_stream_release_audio(rx, &ain);
        }
    }

    oavx_stream_close(rx);
    oavx_context_destroy(ctx);
    avx_thread_join(th);
    avx_socket_close(lfd);
    avx_platform_sockets_cleanup();
    return 0;
}
