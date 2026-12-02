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

static void sleep_ms(long ms) {
    avx_sleep_ms((uint32_t)ms);
}

int main(int argc, char **argv) {
    if (argc < 5) {
        fprintf(stderr,
                "Usage: %s <mode:raw_flt|raw_s16|opus|adpcm10|fs_44_48|fs_96_48> <in_rate> <in_f32> <out_f32>\n",
                argv[0]);
        return 1;
    }

    const char *mode = argv[1];
    uint32_t in_rate = (uint32_t)atoi(argv[2]);
    const char *in_path = argv[3];
    const char *out_path = argv[4];

    FILE *fin = fopen(in_path, "rb");
    if (!fin) {
        perror("fopen in");
        return 1;
    }
    fseek(fin, 0, SEEK_END);
    long fsz = ftell(fin);
    if (fsz <= 0) {
        fclose(fin);
        return 1;
    }
    fseek(fin, 0, SEEK_SET);
    uint32_t total_in = (uint32_t)((size_t)fsz / sizeof(float));
    float *mono_in = (float *)malloc((size_t)fsz);
    if (!mono_in || fread(mono_in, sizeof(float), total_in, fin) != total_in) {
        free(mono_in);
        fclose(fin);
        return 1;
    }
    fclose(fin);

    bool use_fs = (strcmp(mode, "fs_44_48") == 0 || strcmp(mode, "fs_96_48") == 0);
    uint16_t ch = (strcmp(mode, "adpcm10") == 0) ? 10 : 2;
    uint32_t out_rate = use_fs ? 48000 : in_rate;
    oavx_audio_compression_mode_e comp = (strcmp(mode, "opus") == 0 || strcmp(mode, "adpcm10") == 0)
                                             ? OAVX_AUDIO_COMPRESSION_MANUAL
                                             : OAVX_AUDIO_COMPRESSION_OFF;
    bool use_s16 = (strcmp(mode, "raw_s16") == 0);

    oavx_context_t *ctx = oavx_context_create();
    oavx_stream_config_t tx_cfg = {.name = "BenchPipeTx", .direction = OAVX_DIR_TRANSMIT, .clock_sync = false};
    oavx_stream_t *tx = oavx_stream_open(ctx, &tx_cfg);
    if (comp != OAVX_AUDIO_COMPRESSION_OFF) {
        oavx_stream_set_audio_compression(tx, comp, (ch > 8) ? 512 : 128);
    }
    const oavx_endpoint_t *ep = oavx_stream_get_endpoint(tx);

    oavx_stream_config_t rx_cfg = {.name = "BenchPipeRx",
                                   .endpoint = ep->address,
                                   .direction = OAVX_DIR_RECEIVE,
                                   .bandwidth = OAVX_BANDWIDTH_HIGHEST,
                                   .clock_sync = false};
    oavx_stream_t *rx = oavx_stream_open(ctx, &rx_cfg);
    oavx_stream_get_connection_count(tx, 500);
    oavx_framesync_t *fs = use_fs ? oavx_framesync_create(rx) : NULL;

    uint32_t chunk_in = in_rate / 50;   /* 20 ms */
    uint32_t chunk_out = out_rate / 50; /* 20 ms */
    float *flt_in = (float *)malloc((size_t)chunk_in * ch * sizeof(float));
    int16_t *s16_in = (int16_t *)malloc((size_t)chunk_in * ch * sizeof(int16_t));

    FILE *fout = fopen(out_path, "wb");
    uint32_t sent = 0;

    while (sent + chunk_in <= total_in) {
        for (uint32_t i = 0; i < chunk_in; ++i) {
            float v = mono_in[sent + i];
            for (uint16_t c = 0; c < ch; ++c) {
                flt_in[(size_t)i * ch + c] = v;
                float scaled = v * 32768.0f;
                if (scaled > 32767.0f) scaled = 32767.0f;
                if (scaled < -32768.0f) scaled = -32768.0f;
                s16_in[(size_t)i * ch + c] = (int16_t)scaled;
            }
        }
        oavx_audio_frame_t af = {.sample_rate = in_rate,
                                 .channels = ch,
                                 .frames = chunk_in,
                                 .format = use_s16 ? OAVX_AUDIO_FMT_S16_INTERLEAVED : OAVX_AUDIO_FMT_FLT_INTERLEAVED,
                                 .planes = {use_s16 ? (void *)s16_in : (void *)flt_in},
                                 .pts_ns = (int64_t)((uint64_t)sent * 1000000000ULL / in_rate)};
        oavx_stream_send_audio(tx, &af);
        sent += chunk_in;
        sleep_ms(3);

        if (use_fs) {
            while (oavx_framesync_audio_queue_depth(fs) >= (int)chunk_in + 32) {
                oavx_audio_frame_t cap;
                memset(&cap, 0, sizeof(cap));
                oavx_framesync_capture_audio(fs, &cap, out_rate, ch, chunk_out);
                if (cap.frames == chunk_out && cap.planes[0]) {
                    fwrite(cap.planes[0], sizeof(float), cap.frames, fout);
                }
                oavx_framesync_free_audio(fs, &cap);
            }
        } else {
            oavx_audio_frame_t ain;
            memset(&ain, 0, sizeof(ain));
            while (oavx_stream_receive(rx, NULL, &ain, NULL, 10) == OAVX_FRAME_TYPE_AUDIO) {
                if (ain.planes[0] && ain.frames > 0) {
                    fwrite(ain.planes[0], sizeof(float), ain.frames, fout);
                }
                oavx_stream_release_audio(rx, &ain);
            }
        }
    }

    sleep_ms(40);
    if (use_fs) {
        while (oavx_framesync_audio_queue_depth(fs) >= (int)chunk_in) {
            oavx_audio_frame_t cap;
            memset(&cap, 0, sizeof(cap));
            oavx_framesync_capture_audio(fs, &cap, out_rate, ch, chunk_out);
            if (cap.frames == chunk_out && cap.planes[0]) {
                fwrite(cap.planes[0], sizeof(float), cap.frames, fout);
            }
            oavx_framesync_free_audio(fs, &cap);
        }
    } else {
        oavx_audio_frame_t ain;
        memset(&ain, 0, sizeof(ain));
        while (oavx_stream_receive(rx, NULL, &ain, NULL, 20) == OAVX_FRAME_TYPE_AUDIO) {
            if (ain.planes[0] && ain.frames > 0) {
                fwrite(ain.planes[0], sizeof(float), ain.frames, fout);
            }
            oavx_stream_release_audio(rx, &ain);
        }
    }

    fclose(fout);
    free(flt_in);
    free(s16_in);
    free(mono_in);
    if (fs) oavx_framesync_destroy(fs);
    oavx_stream_close(rx);
    oavx_stream_close(tx);
    oavx_context_destroy(ctx);
    return 0;
}
