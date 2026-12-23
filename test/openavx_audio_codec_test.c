/*
 * SPDX-License-Identifier: AGPL-3.0-or-later WITH Classpath-exception-2.0
 * Copyright (c) 2026 Saif Mukhtar
 *
 * OpenAVX - High-Performance Audio/Video Network Library
 * test/openavx_audio_codec_test.c - Unit & Verification Suite for Audio Compression (Opus & IMA ADPCM)
 */

#define _DEFAULT_SOURCE
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <math.h>
#include <unistd.h>
#include <assert.h>

#include "openavx.h"
#include "avx_audio_codec.h"
#include "avx_audio.h"
#include "avx_platform.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define ASSERT_TRUE(cond)                                                                                              \
    do {                                                                                                               \
        if (!(cond)) {                                                                                                 \
            fprintf(stderr, "[FAIL] %s:%d: Assertion '%s' failed\n", __FILE__, __LINE__, #cond);                       \
            exit(1);                                                                                                   \
        }                                                                                                              \
    } while (0)

#define ASSERT_EQ(a, b)                                                                                                \
    do {                                                                                                               \
        if ((a) != (b)) {                                                                                              \
            fprintf(stderr, "[FAIL] %s:%d: Assertion '%s == %s' failed (%ld != %ld)\n", __FILE__, __LINE__, #a, #b,    \
                    (long)(a), (long)(b));                                                                             \
            exit(1);                                                                                                   \
        }                                                                                                              \
    } while (0)

#define ASSERT_NEAR(a, b, eps)                                                                                         \
    do {                                                                                                               \
        float _diff = fabsf((float)(a) - (float)(b));                                                                  \
        if (_diff > (eps)) {                                                                                           \
            fprintf(stderr, "[FAIL] %s:%d: Assertion '%s' =~ '%s' failed (diff=%f, eps=%f, a=%f, b=%f)\n", __FILE__,   \
                    __LINE__, #a, #b, _diff, (float)(eps), (float)(a), (float)(b));                                    \
            exit(1);                                                                                                   \
        }                                                                                                              \
    } while (0)

static void wait_for_stream_ready(oavx_stream_t *tx, oavx_stream_t *rx) {
    for (int i = 0; i < 200; ++i) {
        if (oavx_stream_get_connection_count(tx, 10) >= 1 && oavx_stream_get_connection_count(rx, 0) >= 1) {
            avx_sleep_ms(50);
            return;
        }
        avx_sleep_ms(10);
    }
    avx_sleep_ms(50);
}

static oavx_frame_type_t send_and_recv_audio_rudp(oavx_stream_t *tx, oavx_stream_t *rx, oavx_audio_frame_t *a_send,
                                                  oavx_audio_frame_t *a_recv) {
    for (int attempt = 0; attempt < 20; ++attempt) {
        ASSERT_EQ(oavx_stream_send_audio(tx, a_send), OAVX_SUCCESS);
        oavx_frame_type_t ft = oavx_stream_receive(rx, NULL, a_recv, NULL, 100);
        if (ft != OAVX_FRAME_TYPE_NONE) {
            return ft;
        }
    }
    return OAVX_FRAME_TYPE_NONE;
}

/* Helper: Generate planar sine wave */
static void generate_sine_wave(float *plane, int samples, int sample_rate, float freq, float amplitude) {
    for (int i = 0; i < samples; ++i) {
        plane[i] = amplitude * sinf((float)(2.0 * M_PI * freq * (double)i / (double)sample_rate));
    }
}

/* ========================================================================= */
/* TEST 1: PURE C99 IMA ADPCM ENCODE / DECODE ROUNDTRIP                      */
/* ========================================================================= */

static void test_adpcm_roundtrip(void) {
    printf("[*] 1. Testing Pure C99 IMA ADPCM Multi-Channel Roundtrip...\n");

    const int channel_configs[] = {1, 2, 4, 6, 8, 16, 32};
    const int num_configs = sizeof(channel_configs) / sizeof(channel_configs[0]);
    const int samples = 960;
    const int sample_rate = 48000;

    for (int c_idx = 0; c_idx < num_configs; ++c_idx) {
        int channels = channel_configs[c_idx];
        printf("    -> Testing ADPCM with %d channel(s)...\n", channels);

        float *in_planes[32];
        float *out_planes[32];
        for (int c = 0; c < channels; ++c) {
            in_planes[c] = (float *)malloc(samples * sizeof(float));
            out_planes[c] = (float *)malloc(samples * sizeof(float));
            float freq = 220.0f * (float)(c + 1);
            generate_sine_wave(in_planes[c], samples, sample_rate, freq, 0.8f);
            memset(out_planes[c], 0, samples * sizeof(float));
        }

        /* Encode planar float to ADPCM */
        uint8_t adpcm_buf[65536];
        size_t encoded_bytes = avx_adpcm_encode_planar_float((const float *const *)in_planes, channels, samples,
                                                             adpcm_buf, sizeof(adpcm_buf));

        ASSERT_TRUE(encoded_bytes > 0);
        /* Expected size: 8-byte global header + per-channel (4-byte header + (samples - 1)/2 nibbles) */
        size_t expected_size = 8 + (size_t)channels * (4 + (samples > 1 ? (size_t)(samples - 1 + 1) / 2 : 0));
        ASSERT_EQ(encoded_bytes, expected_size);

        /* Decode ADPCM back to planar float */
        int decoded_samples = avx_adpcm_decode_to_planar_float(adpcm_buf, encoded_bytes, channels, out_planes, samples);

        ASSERT_EQ(decoded_samples, samples);

        /* Verify accuracy: IMA ADPCM is 4-bit lossy, check max sample difference < 0.12 */
        for (int c = 0; c < channels; ++c) {
            float max_diff = 0.0f;
            float energy_in = 0.0f;
            float energy_out = 0.0f;
            for (int s = 0; s < samples; ++s) {
                float diff = fabsf(in_planes[c][s] - out_planes[c][s]);
                if (diff > max_diff) max_diff = diff;
                energy_in += in_planes[c][s] * in_planes[c][s];
                energy_out += out_planes[c][s] * out_planes[c][s];
            }
            ASSERT_TRUE(max_diff < 0.12f);
            ASSERT_TRUE(energy_out > 0.5f * energy_in);
            free(in_planes[c]);
            free(out_planes[c]);
        }
        printf("       [+] %d channel(s) passed successfully (compression ratio: 8:1 over float32)\n", channels);
    }
}

/* ========================================================================= */
/* TEST 2: OPUS MULTISTREAM DYNAMIC ENCODER / DECODER MATRIX                  */
/* ========================================================================= */

static void test_opus_multistream(void) {
    printf("[*] 2. Testing Opus Multi-Stream Dynamic Codec (or ADPCM Fallback)...\n");

    bool has_opus = avx_audio_codec_has_opus();
    printf("    -> Host libopus runtime status: %s\n",
           has_opus ? "LOADED DYNAMICALLY (dlopen)" : "ABSENT (will test ADPCM fallback)");

    const int channel_configs[] = {1, 2, 4, 6, 8};
    const int num_configs = sizeof(channel_configs) / sizeof(channel_configs[0]);
    const int samples = 960;
    const int sample_rate = 48000;

    for (int c_idx = 0; c_idx < num_configs; ++c_idx) {
        int channels = channel_configs[c_idx];
        printf("    -> Testing encoder/decoder with %d channel(s)...\n", channels);

        avx_audio_encoder_t *enc = avx_audio_encoder_create(sample_rate, channels, AVX_AUDIO_CODEC_OPUS, 0);
        ASSERT_TRUE(enc != NULL);

        if (has_opus) {
            ASSERT_EQ(avx_audio_encoder_get_codec(enc), AVX_AUDIO_CODEC_OPUS);
            ASSERT_EQ(avx_audio_encoder_get_fourcc(enc), OAVX_FOURCC_AUDIO_TYPE_OPUS);
        } else {
            ASSERT_EQ(avx_audio_encoder_get_codec(enc), AVX_AUDIO_CODEC_ADPCM);
            ASSERT_EQ(avx_audio_encoder_get_fourcc(enc), OAVX_FOURCC_AUDIO_TYPE_ADPC);
        }

        uint32_t active_fourcc = avx_audio_encoder_get_fourcc(enc);
        avx_audio_decoder_t *dec = avx_audio_decoder_create(sample_rate, channels, active_fourcc);
        ASSERT_TRUE(dec != NULL);

        float *in_planes[8];
        float *out_planes[8];
        for (int c = 0; c < channels; ++c) {
            in_planes[c] = (float *)malloc(samples * sizeof(float));
            out_planes[c] = (float *)malloc(samples * sizeof(float));
            float freq = 300.0f + (float)c * 150.0f;
            generate_sine_wave(in_planes[c], samples, sample_rate, freq, 0.7f);
            memset(out_planes[c], 0, samples * sizeof(float));
        }

        /* Feed 960 samples into encoder */
        bool fed = avx_audio_encoder_feed(enc, (const float *const *)in_planes, samples, 1000000000LL);
        ASSERT_TRUE(fed);

        uint8_t pkt[65536];
        size_t pkt_size = 0;
        int out_samples = 0;
        int64_t out_pts = 0;
        uint32_t out_fourcc = 0;

        bool pulled = avx_audio_encoder_pull(enc, pkt, sizeof(pkt), &pkt_size, &out_samples, &out_pts, &out_fourcc);
        ASSERT_TRUE(pulled);
        ASSERT_TRUE(pkt_size > 0);
        ASSERT_EQ(out_samples, samples);
        ASSERT_EQ(out_fourcc, active_fourcc);

        /* Decode packet back into planar buffers */
        int decoded = avx_audio_decoder_decode(dec, out_fourcc, pkt, pkt_size, out_planes, samples);
        ASSERT_EQ(decoded, samples);

        /* Verify output has energy and no nan/inf */
        for (int c = 0; c < channels; ++c) {
            float energy = 0.0f;
            for (int s = 0; s < samples; ++s) {
                ASSERT_TRUE(!isnan(out_planes[c][s]) && !isinf(out_planes[c][s]));
                energy += out_planes[c][s] * out_planes[c][s];
            }
            ASSERT_TRUE(energy > 1.0f);
            free(in_planes[c]);
            free(out_planes[c]);
        }

        avx_audio_decoder_destroy(dec);
        avx_audio_encoder_destroy(enc);
        printf("       [+] %d channel(s) encoder/decoder roundtrip verified\n", channels);
    }
}

/* ========================================================================= */
/* TEST 3: IRREGULAR CHUNK ACCUMULATOR & FLUSH ENGINE                        */
/* ========================================================================= */

static void test_accumulator_and_flush(void) {
    printf("[*] 3. Testing 20 ms Chunk Accumulator & Flush Engine (60 fps 800-sample feeds)...\n");

    const int channels = 2;
    const int sample_rate = 48000;
    const int feed_frames = 800; /* Typical 48 kHz audio per frame at 60 fps */

    avx_audio_encoder_t *enc = avx_audio_encoder_create(sample_rate, channels, AVX_AUDIO_CODEC_OPUS, 128);
    ASSERT_TRUE(enc != NULL);

    float *in_planes[2];
    in_planes[0] = (float *)malloc(feed_frames * sizeof(float));
    in_planes[1] = (float *)malloc(feed_frames * sizeof(float));
    generate_sine_wave(in_planes[0], feed_frames, sample_rate, 440.0f, 0.8f);
    generate_sine_wave(in_planes[1], feed_frames, sample_rate, 880.0f, 0.8f);

    uint8_t pkt[65536];
    size_t pkt_size = 0;
    int out_samples = 0;
    int64_t out_pts = 0;
    uint32_t out_fourcc = 0;

    bool is_opus = (avx_audio_encoder_get_codec(enc) == AVX_AUDIO_CODEC_OPUS);

    if (is_opus) {
        /* Feed 1: 800 samples in accumulator (Opus needs 960). Pull should return false! */
        bool fed1 = avx_audio_encoder_feed(enc, (const float *const *)in_planes, feed_frames, 1000LL);
        ASSERT_TRUE(fed1);
        bool pulled1 = avx_audio_encoder_pull(enc, pkt, sizeof(pkt), &pkt_size, &out_samples, &out_pts, &out_fourcc);
        ASSERT_TRUE(!pulled1);
        printf("    [+] Feed 1 (800 samples): Correctly buffered, pull deferred\n");

        /* Feed 2: 800 samples (total 1600 samples). Pull should return 960 samples! Remaining 640. */
        bool fed2 = avx_audio_encoder_feed(enc, (const float *const *)in_planes, feed_frames, 2000LL);
        ASSERT_TRUE(fed2);
        bool pulled2 = avx_audio_encoder_pull(enc, pkt, sizeof(pkt), &pkt_size, &out_samples, &out_pts, &out_fourcc);
        ASSERT_TRUE(pulled2);
        ASSERT_EQ(out_samples, 960);
        printf("    [+] Feed 2 (800 samples, total 1600): Pulled 960 samples successfully\n");

        /* Second pull without feeding should return false because only 640 remain (< 960) */
        bool pulled2_sub =
            avx_audio_encoder_pull(enc, pkt, sizeof(pkt), &pkt_size, &out_samples, &out_pts, &out_fourcc);
        ASSERT_TRUE(!pulled2_sub);

        /* Flush: Should encode the remaining samples (zero-padded to 960 for Opus RFC 6716 boundary) */
        bool flushed = avx_audio_encoder_flush(enc, pkt, sizeof(pkt), &pkt_size, &out_samples, &out_pts, &out_fourcc);
        ASSERT_TRUE(flushed);
        ASSERT_EQ(out_samples, 960);
        printf("    [+] Flush: Flushed remaining samples cleanly (out_samples=%d)\n", out_samples);
    } else {
        /* ADPCM fallback encodes arbitrary accumulated sample counts immediately without 960-sample framing */
        bool fed1 = avx_audio_encoder_feed(enc, (const float *const *)in_planes, feed_frames, 1000LL);
        ASSERT_TRUE(fed1);
        bool pulled1 = avx_audio_encoder_pull(enc, pkt, sizeof(pkt), &pkt_size, &out_samples, &out_pts, &out_fourcc);
        ASSERT_TRUE(pulled1);
        ASSERT_EQ(out_samples, feed_frames);
        ASSERT_EQ(out_pts, 1000LL);
        ASSERT_TRUE(!avx_audio_encoder_pull(enc, pkt, sizeof(pkt), &pkt_size, &out_samples, &out_pts, &out_fourcc));
        printf("    [+] ADPCM Feed 1 (800 samples): Pulled immediately cleanly\n");

        bool fed2 = avx_audio_encoder_feed(enc, (const float *const *)in_planes, 640, 2000LL);
        ASSERT_TRUE(fed2);
        bool flushed = avx_audio_encoder_flush(enc, pkt, sizeof(pkt), &pkt_size, &out_samples, &out_pts, &out_fourcc);
        ASSERT_TRUE(flushed);
        ASSERT_EQ(out_samples, 640);
        ASSERT_EQ(out_pts, 2000LL);
        printf("    [+] ADPCM Flush (640 samples): Flushed cleanly (out_samples=%d)\n", out_samples);
    }

    /* Subsequent pull and flush should return false (accumulator empty) */
    ASSERT_TRUE(!avx_audio_encoder_pull(enc, pkt, sizeof(pkt), &pkt_size, &out_samples, &out_pts, &out_fourcc));
    ASSERT_TRUE(!avx_audio_encoder_flush(enc, pkt, sizeof(pkt), &pkt_size, &out_samples, &out_pts, &out_fourcc));

    free(in_planes[0]);
    free(in_planes[1]);
    avx_audio_encoder_destroy(enc);
    printf("    [+] Accumulator and flush verified\n");
}

/* ========================================================================= */
/* TEST 4: END-TO-END STREAM TRANSMIT & RECEIVE WITH AUDIO COMPRESSION        */
/* ========================================================================= */

static void test_stream_compressed_loopback(void) {
    printf("[*] 4. Testing End-to-End Stream Pipeline with Compressed Audio ('AVXO')...\n");

    oavx_context_t *ctx = oavx_context_create();
    ASSERT_TRUE(ctx != NULL);

    oavx_stream_config_t tx_cfg = {
        .name = "OAVX_COMP_AUDIO_STREAM", .direction = OAVX_DIR_TRANSMIT, .clock_sync = false, .groups = "Public"};
    oavx_stream_t *tx = oavx_stream_open(ctx, &tx_cfg);
    ASSERT_TRUE(tx != NULL);

    const oavx_endpoint_t *ep = oavx_stream_get_endpoint(tx);
    ASSERT_TRUE(ep != NULL && ep->address != NULL);

    /* Enable Manual Audio Compression with 192 kbps target */
    oavx_status_t st = oavx_stream_set_audio_compression(tx, OAVX_AUDIO_COMPRESSION_MANUAL, 192);
    ASSERT_EQ(st, OAVX_SUCCESS);

    oavx_stream_config_t rx_cfg = {.name = "OAVX_COMP_AUDIO_STREAM",
                                   .endpoint = ep->address,
                                   .direction = OAVX_DIR_RECEIVE,
                                   .color_format = OAVX_COLOR_FORMAT_UYVY_RGBA,
                                   .bandwidth = OAVX_BANDWIDTH_HIGHEST,
                                   .groups = "Public"};
    oavx_stream_t *rx = oavx_stream_open(ctx, &rx_cfg);
    ASSERT_TRUE(rx != NULL);

    /* Wait for both sides of the connection handshake to complete */
    wait_for_stream_ready(tx, rx);

    /* Transmit 5.1 Surround audio frames (6 channels, 48 kHz, 960 frames = 20 ms) */
    const int channels = 6;
    const int frames = 960;
    const int sample_rate = 48000;

    float *tx_planes[6];
    for (int c = 0; c < channels; ++c) {
        tx_planes[c] = (float *)malloc(frames * sizeof(float));
        generate_sine_wave(tx_planes[c], frames, sample_rate, 440.0f + (float)c * 100.0f, 0.7f);
    }

    oavx_audio_frame_t a_send;
    memset(&a_send, 0, sizeof(a_send));
    a_send.sample_rate = sample_rate;
    a_send.channels = channels;
    a_send.frames = frames;
    a_send.format = OAVX_AUDIO_FMT_FLT_PLANAR;
    a_send.stride_bytes = frames * sizeof(float);
    a_send.pts_ns = 1234567890LL;
    for (int c = 0; c < channels; ++c) {
        a_send.planes[c] = tx_planes[c];
    }

    oavx_status_t send_st = oavx_stream_send_audio(tx, &a_send);
    ASSERT_EQ(send_st, OAVX_SUCCESS);

    /* Receive on the other side */
    oavx_video_frame_t v_recv;
    oavx_audio_frame_t a_recv;
    oavx_metadata_frame_t m_recv;
    memset(&v_recv, 0, sizeof(v_recv));
    memset(&a_recv, 0, sizeof(a_recv));
    memset(&m_recv, 0, sizeof(m_recv));

    oavx_frame_type_t ft = oavx_stream_receive(rx, &v_recv, &a_recv, &m_recv, 1000);
    ASSERT_EQ(ft, OAVX_FRAME_TYPE_AUDIO);

    /* Verify decoded audio frame properties */
    ASSERT_EQ(a_recv.sample_rate, (uint32_t)sample_rate);
    ASSERT_EQ(a_recv.channels, (uint16_t)channels);
    ASSERT_EQ(a_recv.frames, (uint32_t)frames);
    ASSERT_EQ(a_recv.format, OAVX_AUDIO_FMT_FLT_PLANAR);
    ASSERT_EQ(a_recv.pts_ns, 1234567890LL);
    ASSERT_TRUE(a_recv.planes[0] != NULL);
    ASSERT_TRUE(a_recv.planes[5] != NULL);

    /* Check telemetry */
    oavx_telemetry_t telem;
    ASSERT_TRUE(oavx_stream_get_telemetry(tx, &telem));
    ASSERT_TRUE(telem.audio_frames_total >= 1);
    ASSERT_TRUE(telem.total_wire_bytes > 0);

    oavx_stream_release_audio(rx, &a_recv);

    for (int c = 0; c < channels; ++c) {
        free(tx_planes[c]);
    }

    oavx_stream_close(rx);
    oavx_stream_close(tx);
    oavx_context_destroy(ctx);
    printf("    [+] End-to-end compressed audio transmission verified\n");
}

/* ========================================================================= */
/* TEST 5: ADPCM CORRUPTED / OVERFLOW HEADER RESILIENCE (FUZZER REGRESSION)  */
/* ========================================================================= */

static void test_adpcm_fuzz_bounds(void) {
    printf("[*] 5. Testing ADPCM corrupted / overflow header resilience...\n");

    /* Buffer with 'AD' header and byte 7 = 0xFF (tests signed int shift overflow) */
    uint8_t corrupt_hdr[32];
    memset(corrupt_hdr, 0, sizeof(corrupt_hdr));
    corrupt_hdr[0] = 0x41; /* 'A' */
    corrupt_hdr[1] = 0x44; /* 'D' */
    corrupt_hdr[2] = 2;    /* 2 channels */
    corrupt_hdr[3] = 0;
    corrupt_hdr[4] = 0x00;
    corrupt_hdr[5] = 0x00;
    corrupt_hdr[6] = 0x00;
    corrupt_hdr[7] = 0xFF; /* 255 in MSB: previously caused UBSan signed shift overflow */

    float p0[100], p1[100];
    float *out_planes[2] = {p0, p1};

    int ret = avx_adpcm_decode_to_planar_float(corrupt_hdr, sizeof(corrupt_hdr), 2, out_planes, 100);
    ASSERT_EQ(ret, -1);

    /* Zero samples */
    corrupt_hdr[7] = 0x00;
    ret = avx_adpcm_decode_to_planar_float(corrupt_hdr, sizeof(corrupt_hdr), 2, out_planes, 100);
    ASSERT_EQ(ret, -1);

    /* Truncated buffer */
    ret = avx_adpcm_decode_to_planar_float(corrupt_hdr, 4, 2, out_planes, 100);
    ASSERT_EQ(ret, -1);

    /* Non-positive max_samples boundary checks */
    ret = avx_adpcm_decode_to_planar_float(corrupt_hdr, sizeof(corrupt_hdr), 2, out_planes, 0);
    ASSERT_EQ(ret, -1);
    ret = avx_adpcm_decode_to_planar_float(corrupt_hdr, sizeof(corrupt_hdr), 2, out_planes, -1);
    ASSERT_EQ(ret, -1);

    printf("    [+] ADPCM header boundary and shift overflow protection verified\n");
}

/* ========================================================================= */
/* TEST 6: MULTI-CHANNEL LIVE TRANSPORT (16-CH SDI & 32-CH DAW)              */
/* ========================================================================= */

static void test_multichannel_transport_16ch_32ch(void) {
    printf("[*] 6. Testing End-to-End Multi-Channel Broadcast Transport (16ch & 32ch)...\n");

    oavx_context_t *ctx = oavx_context_create();
    ASSERT_TRUE(ctx != NULL);

    /* --------------------------------------------------------------------- */
    /* PART A: 16-Channel Broadcast SDI Audio Stream over TCP                */
    /* --------------------------------------------------------------------- */
    printf("    -> Part A: 16-Channel SDI Broadcast Stream over TCP...\n");
    {
        oavx_stream_config_t tx_cfg = {
            .name = "OAVX_16CH_SDI_FEED", .direction = OAVX_DIR_TRANSMIT, .clock_sync = false, .groups = "Public"};
        oavx_stream_t *tx = oavx_stream_open(ctx, &tx_cfg);
        ASSERT_TRUE(tx != NULL);

        const oavx_endpoint_t *ep = oavx_stream_get_endpoint(tx);
        ASSERT_TRUE(ep != NULL && ep->address != NULL);

        oavx_stream_config_t rx_cfg = {.name = "OAVX_16CH_SDI_RECV",
                                       .endpoint = ep->address,
                                       .direction = OAVX_DIR_RECEIVE,
                                       .color_format = OAVX_COLOR_FORMAT_UYVY_RGBA,
                                       .bandwidth = OAVX_BANDWIDTH_HIGHEST,
                                       .groups = "Public"};
        oavx_stream_t *rx = oavx_stream_open(ctx, &rx_cfg);
        ASSERT_TRUE(rx != NULL);

        wait_for_stream_ready(tx, rx);

        const int channels = 16;
        const int frames = 960;
        const int sample_rate = 48000;

        float *tx_planes[16];
        for (int c = 0; c < channels; ++c) {
            tx_planes[c] = (float *)malloc(frames * sizeof(float));
            generate_sine_wave(tx_planes[c], frames, sample_rate, 100.0f * (float)(c + 1), 0.75f);
        }

        oavx_audio_frame_t a_send;
        memset(&a_send, 0, sizeof(a_send));
        a_send.sample_rate = sample_rate;
        a_send.channels = channels;
        a_send.frames = frames;
        a_send.format = OAVX_AUDIO_FMT_FLT_PLANAR;
        a_send.stride_bytes = frames * sizeof(float);
        a_send.pts_ns = 2000000000LL;
        a_send.channel_mask = avx_audio_layout_to_mask(AVX_AUDIO_LAYOUT_BROADCAST_16CH);
        for (int c = 0; c < channels; ++c) {
            a_send.planes[c] = tx_planes[c];
        }

        oavx_status_t send_st = oavx_stream_send_audio(tx, &a_send);
        ASSERT_EQ(send_st, OAVX_SUCCESS);

        oavx_audio_frame_t a_recv;
        memset(&a_recv, 0, sizeof(a_recv));
        oavx_frame_type_t ft = oavx_stream_receive(rx, NULL, &a_recv, NULL, 1000);
        ASSERT_EQ(ft, OAVX_FRAME_TYPE_AUDIO);

        ASSERT_EQ(a_recv.sample_rate, (uint32_t)sample_rate);
        ASSERT_EQ(a_recv.channels, 16);
        ASSERT_EQ(a_recv.frames, (uint32_t)frames);
        ASSERT_EQ(a_recv.format, OAVX_AUDIO_FMT_FLT_PLANAR);
        ASSERT_EQ(a_recv.channel_mask, avx_audio_layout_to_mask(AVX_AUDIO_LAYOUT_BROADCAST_16CH));

        /* Verify bit-exact fidelity across all 16 channels */
        for (int c = 0; c < channels; ++c) {
            ASSERT_TRUE(a_recv.planes[c] != NULL);
            const float *rx_plane = (const float *)a_recv.planes[c];
            for (int s = 0; s < frames; ++s) {
                ASSERT_NEAR(rx_plane[s], tx_planes[c][s], 1e-6f);
            }
        }
        for (int c = channels; c < OAVX_MAX_AUDIO_CHANNELS; ++c) {
            ASSERT_TRUE(a_recv.planes[c] == NULL);
        }

        oavx_stream_release_audio(rx, &a_recv);
        for (int c = 0; c < channels; ++c)
            free(tx_planes[c]);

        oavx_stream_close(rx);
        oavx_stream_close(tx);
        printf("       [+] 16-channel uncompressed SDI stream verified with bit-exact fidelity\n");
    }

    /* --------------------------------------------------------------------- */
    /* PART B: 32-Channel Pro-Audio / Dante DAW Stream over TCP              */
    /* --------------------------------------------------------------------- */
    printf("    -> Part B: 32-Channel Pro-Audio Matrix Stream over TCP...\n");
    {
        oavx_stream_config_t tx_cfg = {
            .name = "OAVX_32CH_DAW_FEED", .direction = OAVX_DIR_TRANSMIT, .clock_sync = false, .groups = "Public"};
        oavx_stream_t *tx = oavx_stream_open(ctx, &tx_cfg);
        ASSERT_TRUE(tx != NULL);

        const oavx_endpoint_t *ep = oavx_stream_get_endpoint(tx);
        ASSERT_TRUE(ep != NULL && ep->address != NULL);

        oavx_stream_config_t rx_cfg = {.name = "OAVX_32CH_DAW_RECV",
                                       .endpoint = ep->address,
                                       .direction = OAVX_DIR_RECEIVE,
                                       .color_format = OAVX_COLOR_FORMAT_UYVY_RGBA,
                                       .bandwidth = OAVX_BANDWIDTH_HIGHEST,
                                       .groups = "Public"};
        oavx_stream_t *rx = oavx_stream_open(ctx, &rx_cfg);
        ASSERT_TRUE(rx != NULL);

        wait_for_stream_ready(tx, rx);

        const int channels = 32;
        const int frames = 960;
        const int sample_rate = 48000;

        float *tx_planes[32];
        for (int c = 0; c < channels; ++c) {
            tx_planes[c] = (float *)malloc(frames * sizeof(float));
            generate_sine_wave(tx_planes[c], frames, sample_rate, 50.0f * (float)(c + 1), 0.70f);
        }

        oavx_audio_frame_t a_send;
        memset(&a_send, 0, sizeof(a_send));
        a_send.sample_rate = sample_rate;
        a_send.channels = channels;
        a_send.frames = frames;
        a_send.format = OAVX_AUDIO_FMT_FLT_PLANAR;
        a_send.stride_bytes = frames * sizeof(float);
        a_send.pts_ns = 3000000000LL;
        a_send.channel_mask = avx_audio_layout_to_mask(AVX_AUDIO_LAYOUT_BROADCAST_32CH);
        for (int c = 0; c < channels; ++c) {
            a_send.planes[c] = tx_planes[c];
        }

        oavx_status_t send_st = oavx_stream_send_audio(tx, &a_send);
        ASSERT_EQ(send_st, OAVX_SUCCESS);

        oavx_audio_frame_t a_recv;
        memset(&a_recv, 0, sizeof(a_recv));
        oavx_frame_type_t ft = oavx_stream_receive(rx, NULL, &a_recv, NULL, 1000);
        ASSERT_EQ(ft, OAVX_FRAME_TYPE_AUDIO);

        ASSERT_EQ(a_recv.sample_rate, (uint32_t)sample_rate);
        ASSERT_EQ(a_recv.channels, 32);
        ASSERT_EQ(a_recv.frames, (uint32_t)frames);
        ASSERT_EQ(a_recv.format, OAVX_AUDIO_FMT_FLT_PLANAR);
        ASSERT_EQ(a_recv.channel_mask, avx_audio_layout_to_mask(AVX_AUDIO_LAYOUT_BROADCAST_32CH));

        /* Verify bit-exact fidelity across all 32 channels */
        for (int c = 0; c < channels; ++c) {
            ASSERT_TRUE(a_recv.planes[c] != NULL);
            const float *rx_plane = (const float *)a_recv.planes[c];
            for (int s = 0; s < frames; ++s) {
                ASSERT_NEAR(rx_plane[s], tx_planes[c][s], 1e-6f);
            }
        }

        oavx_stream_release_audio(rx, &a_recv);
        for (int c = 0; c < channels; ++c)
            free(tx_planes[c]);

        oavx_stream_close(rx);
        oavx_stream_close(tx);
        printf("       [+] 32-channel uncompressed Pro-Audio stream verified with bit-exact fidelity\n");
    }

    /* --------------------------------------------------------------------- */
    /* PART C: 16-Channel Broadcast SDI Audio Stream over RUDP               */
    /* --------------------------------------------------------------------- */
    printf("    -> Part C: 16-Channel SDI Broadcast Stream over RUDP...\n");
    {
        oavx_stream_config_t tx_cfg = {.name = "OAVX_16CH_RUDP_FEED",
                                       .direction = OAVX_DIR_TRANSMIT,
                                       .transport = OAVX_TRANSPORT_RUDP,
                                       .clock_sync = false,
                                       .groups = "Public"};
        oavx_stream_t *tx = oavx_stream_open(ctx, &tx_cfg);
        ASSERT_TRUE(tx != NULL);

        const oavx_endpoint_t *ep = oavx_stream_get_endpoint(tx);
        ASSERT_TRUE(ep != NULL && ep->address != NULL);

        oavx_stream_config_t rx_cfg = {.name = "OAVX_16CH_RUDP_RECV",
                                       .endpoint = ep->address,
                                       .direction = OAVX_DIR_RECEIVE,
                                       .transport = OAVX_TRANSPORT_RUDP,
                                       .color_format = OAVX_COLOR_FORMAT_UYVY_RGBA,
                                       .bandwidth = OAVX_BANDWIDTH_HIGHEST,
                                       .groups = "Public"};
        oavx_stream_t *rx = oavx_stream_open(ctx, &rx_cfg);
        ASSERT_TRUE(rx != NULL);

        wait_for_stream_ready(tx, rx);

        const int channels = 16;
        const int frames = 480;
        const int sample_rate = 48000;

        float *tx_planes[16];
        for (int c = 0; c < channels; ++c) {
            tx_planes[c] = (float *)malloc(frames * sizeof(float));
            generate_sine_wave(tx_planes[c], frames, sample_rate, 120.0f * (float)(c + 1), 0.70f);
        }

        oavx_audio_frame_t a_send;
        memset(&a_send, 0, sizeof(a_send));
        a_send.sample_rate = sample_rate;
        a_send.channels = channels;
        a_send.frames = frames;
        a_send.format = OAVX_AUDIO_FMT_FLT_PLANAR;
        a_send.stride_bytes = frames * sizeof(float);
        a_send.pts_ns = 4000000000LL;
        a_send.channel_mask = avx_audio_layout_to_mask(AVX_AUDIO_LAYOUT_BROADCAST_16CH);
        for (int c = 0; c < channels; ++c) {
            a_send.planes[c] = tx_planes[c];
        }

        oavx_audio_frame_t a_recv;
        memset(&a_recv, 0, sizeof(a_recv));
        oavx_frame_type_t ft = send_and_recv_audio_rudp(tx, rx, &a_send, &a_recv);
        ASSERT_EQ(ft, OAVX_FRAME_TYPE_AUDIO);

        ASSERT_EQ(a_recv.sample_rate, (uint32_t)sample_rate);
        ASSERT_EQ(a_recv.channels, 16);
        ASSERT_EQ(a_recv.frames, (uint32_t)frames);
        ASSERT_EQ(a_recv.format, OAVX_AUDIO_FMT_FLT_PLANAR);
        ASSERT_EQ(a_recv.channel_mask, avx_audio_layout_to_mask(AVX_AUDIO_LAYOUT_BROADCAST_16CH));

        for (int c = 0; c < channels; ++c) {
            ASSERT_TRUE(a_recv.planes[c] != NULL);
            const float *rx_plane = (const float *)a_recv.planes[c];
            for (int s = 0; s < frames; ++s) {
                ASSERT_NEAR(rx_plane[s], tx_planes[c][s], 1e-6f);
            }
        }

        oavx_stream_release_audio(rx, &a_recv);
        for (int c = 0; c < channels; ++c)
            free(tx_planes[c]);

        oavx_stream_close(rx);
        oavx_stream_close(tx);
        printf("       [+] 16-channel RUDP stream verified with bit-exact fidelity\n");
    }

    /* --------------------------------------------------------------------- */
    /* PART D: 32-Channel Pro-Audio Matrix Stream over RUDP                  */
    /* --------------------------------------------------------------------- */
    printf("    -> Part D: 32-Channel Pro-Audio Matrix Stream over RUDP...\n");
    {
        oavx_stream_config_t tx_cfg = {.name = "OAVX_32CH_RUDP_FEED",
                                       .direction = OAVX_DIR_TRANSMIT,
                                       .transport = OAVX_TRANSPORT_RUDP,
                                       .clock_sync = false,
                                       .groups = "Public"};
        oavx_stream_t *tx = oavx_stream_open(ctx, &tx_cfg);
        ASSERT_TRUE(tx != NULL);

        const oavx_endpoint_t *ep = oavx_stream_get_endpoint(tx);
        ASSERT_TRUE(ep != NULL && ep->address != NULL);

        oavx_stream_config_t rx_cfg = {.name = "OAVX_32CH_RUDP_RECV",
                                       .endpoint = ep->address,
                                       .direction = OAVX_DIR_RECEIVE,
                                       .transport = OAVX_TRANSPORT_RUDP,
                                       .color_format = OAVX_COLOR_FORMAT_UYVY_RGBA,
                                       .bandwidth = OAVX_BANDWIDTH_HIGHEST,
                                       .groups = "Public"};
        oavx_stream_t *rx = oavx_stream_open(ctx, &rx_cfg);
        ASSERT_TRUE(rx != NULL);

        wait_for_stream_ready(tx, rx);

        const int channels = 32;
        const int frames = 480;
        const int sample_rate = 48000;

        float *tx_planes[32];
        for (int c = 0; c < channels; ++c) {
            tx_planes[c] = (float *)malloc(frames * sizeof(float));
            generate_sine_wave(tx_planes[c], frames, sample_rate, 60.0f * (float)(c + 1), 0.65f);
        }

        oavx_audio_frame_t a_send;
        memset(&a_send, 0, sizeof(a_send));
        a_send.sample_rate = sample_rate;
        a_send.channels = channels;
        a_send.frames = frames;
        a_send.format = OAVX_AUDIO_FMT_FLT_PLANAR;
        a_send.stride_bytes = frames * sizeof(float);
        a_send.pts_ns = 5000000000LL;
        a_send.channel_mask = avx_audio_layout_to_mask(AVX_AUDIO_LAYOUT_BROADCAST_32CH);
        for (int c = 0; c < channels; ++c) {
            a_send.planes[c] = tx_planes[c];
        }

        oavx_audio_frame_t a_recv;
        memset(&a_recv, 0, sizeof(a_recv));
        oavx_frame_type_t ft = send_and_recv_audio_rudp(tx, rx, &a_send, &a_recv);
        ASSERT_EQ(ft, OAVX_FRAME_TYPE_AUDIO);

        ASSERT_EQ(a_recv.sample_rate, (uint32_t)sample_rate);
        ASSERT_EQ(a_recv.channels, 32);
        ASSERT_EQ(a_recv.frames, (uint32_t)frames);
        ASSERT_EQ(a_recv.format, OAVX_AUDIO_FMT_FLT_PLANAR);
        ASSERT_EQ(a_recv.channel_mask, avx_audio_layout_to_mask(AVX_AUDIO_LAYOUT_BROADCAST_32CH));

        /* Verify bit-exact fidelity across all 32 channels */
        for (int c = 0; c < channels; ++c) {
            ASSERT_TRUE(a_recv.planes[c] != NULL);
            const float *rx_plane = (const float *)a_recv.planes[c];
            for (int s = 0; s < frames; ++s) {
                ASSERT_NEAR(rx_plane[s], tx_planes[c][s], 1e-6f);
            }
        }

        oavx_stream_release_audio(rx, &a_recv);
        for (int c = 0; c < channels; ++c)
            free(tx_planes[c]);

        oavx_stream_close(rx);
        oavx_stream_close(tx);
        printf("       [+] 32-channel RUDP stream verified with bit-exact fidelity\n");
    }

    oavx_context_destroy(ctx);
    printf("  [+] Multi-Channel Broadcast Transport (16ch & 32ch): PASSED\n");
}

static void test_aac_adts_decode(void) {
    printf("[*] 7. Testing Runtime libavcodec AAC-LC Decode (ADTS Prepend)...\n");
    if (!avx_audio_codec_has_aac()) {
        printf("    [~] Skipped (libavcodec AAC decoder not available on host)\n");
        return;
    }

    static const uint8_t aac_au0[] = {
        0xde, 0x02, 0x00, 0x4c, 0x61, 0x76, 0x63, 0x36, 0x32, 0x2e, 0x32, 0x38, 0x2e, 0x31, 0x30, 0x33, 0x00, 0x02,
        0x1c, 0xae, 0x5f, 0x28, 0xac, 0x3d, 0x1b, 0x07, 0x4c, 0x95, 0x9f, 0x3c, 0x7c, 0x78, 0xd7, 0x5c, 0x4b, 0xdb,
        0x5b, 0xd4, 0xcd, 0x10, 0x49, 0x59, 0x2a, 0x87, 0xca, 0x52, 0x00, 0x25, 0x43, 0x0e, 0x47, 0x11, 0x48, 0x95,
        0xbc, 0xa1, 0x1c, 0xb6, 0x0c, 0x96, 0x03, 0x1e, 0x47, 0x27, 0x94, 0x25, 0x8b, 0xc3, 0x91, 0xc7, 0xf0, 0x02,
        0x55, 0xe5, 0x10, 0xde, 0xf0, 0x62, 0x3b, 0xb1, 0xe7, 0x6b, 0x54, 0x2f, 0x12, 0xb7, 0xb4, 0xbc, 0x24, 0xb9,
        0xf9, 0xf5, 0x8c, 0xbc, 0xac, 0xe2, 0x35, 0x98, 0x4a, 0x14, 0x32, 0x36, 0x6c, 0x92, 0xbd, 0x0c, 0x8c, 0x4b,
        0x04, 0xad, 0xa0, 0x8c, 0x1a, 0xe4, 0xac, 0xb0, 0x8c, 0x29, 0x44, 0xa5, 0xc0, 0x23, 0x46, 0x31, 0x29, 0x13,
        0x88, 0xd4, 0x51, 0x27, 0xcd, 0xc7, 0xb0, 0x49, 0x0d, 0x44, 0x58, 0x12, 0x45, 0x21, 0x13, 0x13, 0x02, 0x39,
        0x10, 0x96, 0xc6, 0x41, 0x12, 0xb4, 0x94, 0x00, 0x11, 0x32, 0x09, 0x2c, 0x76, 0x68, 0x7f, 0xe5, 0x58, 0x8b,
        0xfb, 0xd6, 0x6a, 0x89, 0x04, 0x97, 0x69, 0xc9, 0x08, 0x04, 0x46, 0x0b, 0x38, 0x84, 0x42, 0x3a, 0x99, 0x19,
        0xd4, 0x76, 0x31, 0x88, 0x80, 0x17, 0x70, 0xfe, 0x57, 0xf2, 0x5e, 0xd3, 0xf5, 0xef, 0x65, 0xf5, 0xab, 0x14,
        0x97, 0x70, 0x2e, 0xd0, 0xd6, 0x42, 0xff, 0x2d, 0x14, 0x3f, 0xd2, 0xd1, 0x42, 0xfb, 0xef, 0xee, 0xbf, 0x0b,
        0xf6, 0x6a, 0x04, 0x1f, 0x72, 0x99, 0x41, 0xf5, 0x2f, 0x41, 0xf8, 0xaf, 0x89, 0xeb, 0x6e, 0xd5, 0xec, 0xef,
        0xa8, 0xfb, 0x37, 0xae, 0xf8, 0x37, 0x86, 0xf7, 0x97, 0x66, 0xf6, 0xb7, 0x66, 0xf7, 0x57, 0x5a, 0xf5, 0x57,
        0x54, 0xf5, 0x97, 0x34, 0xf2, 0x97, 0x16, 0xf3, 0xb6, 0xcd, 0xe4, 0xad, 0x93, 0xb3, 0xb8, 0xa7, 0x47, 0x6d,
        0x1d, 0x1d, 0xc5, 0x3a, 0xab, 0x5a, 0xec, 0x2c, 0xd3, 0xa6, 0xb1, 0x5d, 0x35, 0x97, 0x74, 0x36, 0x85, 0xcb,
        0xd9, 0xc7, 0x16, 0xcd, 0xb8, 0x56, 0x71, 0xb2, 0xb5, 0x4e, 0x72, 0xcd, 0x3a, 0x8b, 0x15, 0xd4, 0x58, 0x4e,
        0x86, 0xbc, 0x70, 0xac, 0xdb, 0x85, 0x66, 0xdc, 0x2b, 0xb2, 0xef, 0x5d, 0x17, 0x91, 0x70, 0xbd, 0x3b, 0x6d,
        0xe4, 0x5b, 0xcf, 0x2e, 0xd6, 0x75, 0xee, 0x43, 0xb7, 0x6a, 0x38, 0xec, 0xb7, 0x42, 0xd0, 0x74, 0xac, 0x6e,
        0xa5, 0x71, 0xd2, 0xae, 0x39, 0x75, 0xa6, 0xe5, 0xa4, 0xd6, 0xaa, 0xaf, 0xd5, 0x57, 0xea, 0x5a, 0xb3, 0xee,
        0x8d, 0xf6, 0xac, 0xfb, 0x0d, 0x0a, 0xfd, 0xa2, 0x7e, 0xe4, 0x9f, 0xaa, 0xb5, 0x6a, 0xae, 0x8d, 0xf7, 0x46,
        0xfb, 0xa3, 0x7d, 0xab, 0x42, 0xbf, 0x68, 0x9f, 0xae, 0x97, 0x5d, 0x43, 0x42, 0xdd, 0xad, 0xbb, 0x5b, 0x76,
        0xb6, 0x1a, 0xe9, 0x75, 0xd2, 0xee, 0x1a, 0x38, 0x71, 0xe1, 0xc7, 0x57, 0x19, 0x36, 0x49, 0xc7, 0x56, 0x8e,
        0x13, 0x70, 0xd1, 0xc3, 0x8e, 0xae, 0x32, 0x6c, 0x93, 0x65, 0x5c, 0x78, 0x51, 0xc2, 0x8d, 0x34, 0x69, 0xa3,
        0x87, 0x1a, 0xb6, 0x49, 0xc6, 0xae, 0x3a, 0x68, 0xd3, 0x44, 0xb4, 0x4b, 0x45, 0x53, 0x8c, 0xe3, 0x38, 0xcf,
        0x2d, 0x12, 0xa7};
    static const uint8_t aac_au1[] = {
        0x01, 0x62, 0x9c, 0xd9, 0x99, 0x3d, 0xe0, 0x4d, 0xa8, 0xa9, 0x05, 0xdb, 0xaa, 0xc9, 0x10, 0xab, 0x75, 0xc3,
        0x22, 0x4f, 0xff, 0x1f, 0x8b, 0x74, 0xc3, 0xd4, 0xbb, 0x4f, 0xf4, 0xff, 0xf0, 0xd4, 0xfa, 0xd0, 0x4b, 0xb7,
        0x5f, 0xfe, 0x1f, 0xcd, 0x93, 0x5a, 0x8a, 0x57, 0x5f, 0xdf, 0xab, 0x2f, 0x8b, 0xb9, 0x4c, 0xb0, 0x03, 0xfd,
        0xc5, 0x91, 0xa5, 0x8f, 0x32, 0xf2, 0x32, 0xb5, 0xc2, 0x77, 0x20, 0x7b, 0x54, 0xbf, 0xaf, 0x94, 0xed, 0x12,
        0xc0, 0xbf, 0xbc, 0xa7, 0x99, 0x68, 0x51, 0xaf, 0x17, 0xb9, 0x2a, 0x99, 0xae, 0x8a, 0x9c, 0x1f, 0x36, 0xd7,
        0xb6, 0xd6, 0xd9, 0xe0, 0xee, 0xb6, 0xba, 0xec, 0x5c, 0x38, 0x36, 0xd5, 0x35, 0x54, 0x6d, 0xa6, 0xce, 0x66,
        0x18, 0x21, 0x53, 0x4c, 0xb4, 0xcb, 0x44, 0x94, 0x15, 0xa9, 0x6a, 0xd5, 0x21, 0x21, 0x21, 0x37, 0xb3, 0x09,
        0x09, 0x09, 0x09, 0x09, 0x38, 0xee, 0xe1, 0x21, 0x21, 0x27, 0x16, 0xd3, 0xbb, 0x84, 0x84, 0x95, 0x09, 0x9b,
        0x27, 0x77, 0xfe, 0x5e, 0x3f, 0x86, 0x1d, 0x92, 0x88, 0x36, 0x0b, 0x6b, 0x00, 0xe1, 0x21, 0x0b, 0x9c, 0xf2,
        0x6d, 0x92, 0x18, 0x77, 0x7e, 0x12, 0x55, 0xd7, 0xf1, 0xcb, 0xa4, 0x6a, 0xc0, 0x23, 0x56, 0x31, 0x22, 0x8e,
        0x5d, 0xc4, 0xca, 0xca, 0x20, 0xc8, 0xb5, 0xb8, 0x48, 0x84, 0x1f, 0x52, 0x95, 0x47, 0xce, 0xdc, 0x89, 0xef,
        0xfe, 0x07, 0xab, 0x74, 0x5b, 0x96, 0x0a, 0xa3, 0x89, 0xc5, 0x56, 0x5f, 0xa0, 0x92, 0xce, 0xcf, 0x35, 0x6c,
        0xfa, 0xa9, 0x4a, 0xa4, 0xc2, 0x8c, 0x2c, 0xec, 0x73, 0x56, 0xca, 0x55, 0x29, 0x34, 0x30, 0xa3, 0x0b, 0x3b,
        0x3d, 0x22, 0xd9, 0x4a, 0xa3, 0x26, 0x86, 0x14, 0x61, 0x7c, 0x9e, 0x6f, 0x27, 0x5f, 0x76, 0x3d, 0xb8, 0xe1,
        0x8c, 0x93, 0x53, 0x5d, 0x2e, 0xcf, 0x86, 0x38, 0x63, 0x5e, 0x38, 0x4d, 0x23, 0x49, 0x33, 0x3b, 0x13, 0x38,
        0x30, 0x30, 0x30, 0x30, 0x30, 0x31, 0x56, 0x84, 0x83, 0x1b, 0x06, 0x1d, 0x2b, 0x28, 0xa5, 0xbb, 0x77, 0x06,
        0xaf, 0x03, 0x04, 0x04, 0x87, 0x3a, 0xef, 0x79, 0xe1, 0x69, 0x2f, 0xc4, 0x95, 0x0e, 0x58, 0x4f, 0xc0, 0x79,
        0xc2, 0x56, 0xa2, 0x91, 0x38, 0xb1, 0xf0, 0xbf, 0x23, 0xf0, 0x5d, 0x57, 0x2a, 0xb0, 0xe2, 0xac, 0x33, 0xcd,
        0x71, 0x58, 0x99, 0xe9, 0xdc, 0x54, 0xec, 0xf4, 0x6c, 0xf4, 0xec, 0xf4, 0xeb, 0x66, 0xb3, 0xcd, 0x55, 0x35,
        0x6c, 0xa7, 0x1c, 0x31, 0xc3, 0x19, 0x26, 0xad, 0x9d, 0x9e, 0x1e, 0x85, 0xb7, 0x7a, 0xd8, 0xea, 0x38};

    avx_audio_decoder_t *dec = avx_audio_decoder_create(48000, 1, OAVX_FOURCC_AUDIO_TYPE_AAC);
    ASSERT_TRUE(dec != NULL);

    float pcm[2048];
    float *planes[1] = {pcm};
    int n0 = avx_audio_decoder_decode(dec, OAVX_FOURCC_AUDIO_TYPE_AAC, aac_au0, sizeof(aac_au0), planes, 2048);
    ASSERT_EQ(n0, 1024);

    int n1 = avx_audio_decoder_decode(dec, OAVX_FOURCC_AUDIO_TYPE_AAC, aac_au1, sizeof(aac_au1), planes, 2048);
    ASSERT_EQ(n1, 1024);

    float peak = 0.0f;
    for (int i = 0; i < n1; ++i) {
        float a = fabsf(pcm[i]);
        if (a > peak) peak = a;
    }
    ASSERT_TRUE(peak > 0.1f);

    avx_audio_decoder_destroy(dec);
    printf("    [+] AAC-LC decode verified (2x1024 samples, peak=%.3f)\n", (double)peak);
}

/* ------------------------------------------------------------------------- */
/* 8. libopus Packet Loss Concealment (PLC)                                  */
/* ------------------------------------------------------------------------- */
static void test_opus_plc(void) {
    printf("[*] 8. Testing libopus Packet Loss Concealment (PLC)...\n");

    if (!avx_audio_codec_has_opus()) {
        printf("    [~] Host libopus unavailable; skipping Opus PLC test\n");
        return;
    }

    const int sample_rate = 48000;
    const int channels = 2;
    const int frame_size = 960;
    const int num_frames = 8;

    avx_audio_encoder_t *enc = avx_audio_encoder_create(sample_rate, channels, AVX_AUDIO_CODEC_OPUS, 128);
    avx_audio_decoder_t *dec = avx_audio_decoder_create(sample_rate, channels, OAVX_FOURCC_AUDIO_TYPE_OPUS);
    ASSERT_TRUE(enc != NULL && dec != NULL);

    uint8_t pkts[8][4096];
    size_t pkt_lens[8] = {0};
    float in_l[960], in_r[960];

    for (int f = 0; f < num_frames; ++f) {
        for (int i = 0; i < frame_size; ++i) {
            int idx = f * frame_size + i;
            float s = 0.5f * sinf(2.0f * 3.14159265358979f * 440.0f * (float)idx / (float)sample_rate);
            in_l[i] = s;
            in_r[i] = s;
        }
        const float *in_planes[2] = {in_l, in_r};
        ASSERT_TRUE(avx_audio_encoder_feed(enc, in_planes, frame_size, (int64_t)f * 20000000LL));
        int out_samples = 0;
        int64_t out_pts = 0;
        uint32_t out_fourcc = 0;
        ASSERT_TRUE(
            avx_audio_encoder_pull(enc, pkts[f], sizeof(pkts[f]), &pkt_lens[f], &out_samples, &out_pts, &out_fourcc));
        ASSERT_TRUE(pkt_lens[f] > 0);
    }

    float out_l[960], out_r[960];
    float *out_planes[2] = {out_l, out_r};

    /* Prime decoder with frames 0..4 */
    for (int f = 0; f < 5; ++f) {
        ASSERT_EQ(
            avx_audio_decoder_decode(dec, OAVX_FOURCC_AUDIO_TYPE_OPUS, pkts[f], pkt_lens[f], out_planes, frame_size),
            frame_size);
    }

    double base_sum = 0.0;
    for (int i = 0; i < frame_size; ++i)
        base_sum += (double)out_l[i] * (double)out_l[i];
    double base_rms = sqrt(base_sum / (double)frame_size);
    float last_sample_before_drop = out_l[frame_size - 1];

    /* Trigger PLC for dropped frame 5 */
    int plc_frames = avx_audio_decoder_decode(dec, OAVX_FOURCC_AUDIO_TYPE_OPUS, NULL, 0, out_planes, frame_size);
    ASSERT_EQ(plc_frames, frame_size);

    double plc_sum = 0.0;
    for (int i = 0; i < frame_size; ++i)
        plc_sum += (double)out_l[i] * (double)out_l[i];
    double plc_rms = sqrt(plc_sum / (double)frame_size);
    float jump = fabsf(out_l[0] - last_sample_before_drop);

    ASSERT_TRUE(plc_rms > base_rms * 0.5);
    ASSERT_TRUE(jump < 0.15f);

    /* Non-Opus codecs and mismatched NULL/len calls must still be rejected */
    ASSERT_EQ(avx_audio_decoder_decode(dec, OAVX_FOURCC_AUDIO_TYPE_ADPC, NULL, 0, out_planes, frame_size), -1);
    ASSERT_EQ(avx_audio_decoder_decode(dec, OAVX_FOURCC_AUDIO_TYPE_OPUS, NULL, 16, out_planes, frame_size), -1);

    avx_audio_decoder_destroy(dec);
    avx_audio_encoder_destroy(enc);
    printf("    [+] Opus PLC verified (base_rms=%.4f, plc_rms=%.4f, boundary_jump=%.4f)\n", base_rms, plc_rms,
           (double)jump);
}

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    printf("=== OpenAVX Audio Codec Tests ===\n\n");

    test_adpcm_roundtrip();
    test_opus_multistream();
    test_accumulator_and_flush();
    test_stream_compressed_loopback();
    test_adpcm_fuzz_bounds();
    test_multichannel_transport_16ch_32ch();
    test_aac_adts_decode();
    test_opus_plc();

    printf("\n[PASS] openavx_audio_codec_test\n");
    return 0;
}
