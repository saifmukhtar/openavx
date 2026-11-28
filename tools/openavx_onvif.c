/*
 * SPDX-License-Identifier: AGPL-3.0-or-later WITH Classpath-exception-2.0
 * Copyright (c) 2026 Saif Mukhtar
 *
 * OpenAVX - Open Audio-Video eXchange
 * tools/openavx_onvif.c - ONVIF discovery, stream URI, and PTZ CLI subcommand
 */

#define _GNU_SOURCE
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "avx_onvif.h"
#include "avx_platform.h"
#include "openavx.h"
#include "openavx_cli.h"

static void print_usage(const char *prog) {
    printf("OpenAVX ONVIF Camera Tool (Discovery, Stream URI & PTZ)\n");
    printf("Usage: %s <subcommand> [options]\n\n", prog);
    printf("Subcommands:\n");
    printf("  discover                           WS-Discovery probe for ONVIF cameras\n");
    printf("  uri <xaddr>                        Fetch Media/PTZ XAddrs, ProfileToken & RTSP URI\n");
    printf("  ptz <ptz_xaddr> <token> <action>   Control camera PTZ (move | abs | stop | preset)\n\n");
    printf("Common Options:\n");
    printf("  -u, --user <USER>      ONVIF username\n");
    printf("  -p, --pass <PASS>      ONVIF password\n");
    printf("  -i, --profile <IDX>    Profile index for 'uri' (default: 0)\n");
    printf("  -t, --timeout <MS>     Network timeout in ms (default: 2000)\n");
    printf("  -j, --json             Output JSON\n");
    printf("  -q, --quiet            Suppress info banners\n");
    printf("  -h, --help             Display this help and exit\n\n");
    printf("PTZ Actions:\n");
    printf("  move   [--pan X] [--tilt Y] [--zoom Z]   ContinuousMove (-1.0 .. 1.0)\n");
    printf("  abs    [--pan X] [--tilt Y] [--zoom Z]   AbsoluteMove (pan/tilt -1..1, zoom 0..1)\n");
    printf("  stop   [--pan-tilt] [--zoom]             Stop active movement (default: both)\n");
    printf("  preset <preset_token>                    GotoPreset\n\n");
    printf("Examples:\n");
    printf("  %s discover -t 2500\n", prog);
    printf("  %s uri http://192.168.1.50/onvif/device_service -u admin -p secret\n", prog);
    printf("  %s ptz http://192.168.1.50/onvif/ptz_service Profile_1 move --pan 0.5\n", prog);
    printf("  %s ptz http://192.168.1.50/onvif/ptz_service Profile_1 stop\n", prog);
}

static void print_json_str(const char *s) {
    putchar('"');
    for (const char *p = s ? s : ""; *p; ++p) {
        if (*p == '"' || *p == '\\') putchar('\\');
        putchar(*p);
    }
    putchar('"');
}

static int cmd_discover(int argc, char **argv) {
    int timeout_ms = 2000;
    bool json = false;
    bool quiet = false;

    static struct option long_opts[] = {{"timeout", required_argument, 0, 't'},
                                        {"json", no_argument, 0, 'j'},
                                        {"quiet", no_argument, 0, 'q'},
                                        {"help", no_argument, 0, 'h'},
                                        {0, 0, 0, 0}};

    optind = 1;
    int opt;
    while ((opt = getopt_long(argc, argv, "t:jqh", long_opts, NULL)) != -1) {
        switch (opt) {
        case 't':
            timeout_ms = atoi(optarg);
            if (timeout_ms <= 0) timeout_ms = 2000;
            break;
        case 'j':
            json = true;
            break;
        case 'q':
            quiet = true;
            break;
        case 'h':
            print_usage("openavx onvif");
            return 0;
        default:
            return 1;
        }
    }

    if (quiet || json) openavx_cli_set_quiet(true);
    if (!json && !quiet) openavx_cli_header("onvif discover");

    avx_onvif_device_t devs[32];
    int n = avx_onvif_discover(devs, 32, timeout_ms);
    if (n < 0) {
        oavx_log_write(OAVX_LOG_ERROR, "onvif", "WS-Discovery probe failed");
        return 1;
    }

    if (json) {
        printf("[\n");
        for (int i = 0; i < n; ++i) {
            printf("  {\"xaddr\": ");
            print_json_str(devs[i].xaddr);
            printf(", \"name\": ");
            print_json_str(devs[i].name);
            printf(", \"hardware\": ");
            print_json_str(devs[i].hardware);
            printf("}%s\n", (i + 1 < n) ? "," : "");
        }
        printf("]\n");
    } else if (n == 0) {
        printf("No ONVIF devices found (%d ms).\n", timeout_ms);
    } else {
        printf("Discovered %d ONVIF device(s):\n", n);
        for (int i = 0; i < n; ++i) {
            printf("  [%d] %s", i, devs[i].xaddr);
            if (devs[i].name[0] || devs[i].hardware[0]) {
                printf(" (%s%s%s)", devs[i].name, (devs[i].name[0] && devs[i].hardware[0]) ? " / " : "",
                       devs[i].hardware);
            }
            putchar('\n');
        }
    }
    return 0;
}

static int cmd_uri(int argc, char **argv) {
    const char *user = NULL;
    const char *pass = NULL;
    int profile_index = 0;
    int timeout_ms = 2500;
    bool json = false;
    bool quiet = false;

    static struct option long_opts[] = {{"user", required_argument, 0, 'u'},    {"pass", required_argument, 0, 'p'},
                                        {"profile", required_argument, 0, 'i'}, {"timeout", required_argument, 0, 't'},
                                        {"json", no_argument, 0, 'j'},          {"quiet", no_argument, 0, 'q'},
                                        {"help", no_argument, 0, 'h'},          {0, 0, 0, 0}};

    optind = 1;
    int opt;
    while ((opt = getopt_long(argc, argv, "u:p:i:t:jqh", long_opts, NULL)) != -1) {
        switch (opt) {
        case 'u':
            user = optarg;
            break;
        case 'p':
            pass = optarg;
            break;
        case 'i':
            profile_index = atoi(optarg);
            break;
        case 't':
            timeout_ms = atoi(optarg);
            if (timeout_ms <= 0) timeout_ms = 2500;
            break;
        case 'j':
            json = true;
            break;
        case 'q':
            quiet = true;
            break;
        case 'h':
            print_usage("openavx onvif");
            return 0;
        default:
            return 1;
        }
    }

    if (optind >= argc) {
        oavx_log_write(OAVX_LOG_ERROR, "onvif", "Missing <xaddr> argument");
        return 1;
    }
    const char *xaddr = argv[optind];

    if (quiet || json) openavx_cli_set_quiet(true);
    if (!json && !quiet) openavx_cli_header("onvif uri");

    avx_onvif_media_info_t info;
    if (avx_onvif_get_stream_uri(xaddr, user, pass, profile_index, &info, timeout_ms) != 0) {
        oavx_log_write(OAVX_LOG_ERROR, "onvif", "Failed to query stream URI from %s", xaddr);
        return 1;
    }

    if (json) {
        printf("{\"rtsp_uri\": ");
        print_json_str(info.rtsp_uri);
        printf(", \"profile_token\": ");
        print_json_str(info.profile_token);
        printf(", \"media_xaddr\": ");
        print_json_str(info.media_xaddr);
        printf(", \"ptz_xaddr\": ");
        print_json_str(info.ptz_xaddr);
        printf(", \"has_ptz\": %s}\n", info.has_ptz ? "true" : "false");
    } else {
        printf("rtsp_uri      : %s\n", info.rtsp_uri);
        printf("profile_token : %s\n", info.profile_token);
        printf("media_xaddr   : %s\n", info.media_xaddr);
        printf("ptz_xaddr     : %s\n", info.has_ptz ? info.ptz_xaddr : "(none)");
    }
    return 0;
}

static int cmd_ptz(int argc, char **argv) {
    const char *user = NULL;
    const char *pass = NULL;
    int timeout_ms = 2000;
    float pan = 0.0f, tilt = 0.0f, zoom = 0.0f;
    bool stop_pt = false, stop_zoom = false;
    bool quiet = false;

    static struct option long_opts[] = {{"user", required_argument, 0, 'u'},
                                        {"pass", required_argument, 0, 'p'},
                                        {"timeout", required_argument, 0, 't'},
                                        {"pan", required_argument, 0, 'x'},
                                        {"tilt", required_argument, 0, 'y'},
                                        {"zoom", no_argument, 0, 'z'},
                                        {"zoom-val", required_argument, 0, 'Z'},
                                        {"pan-tilt", no_argument, 0, 'P'},
                                        {"quiet", no_argument, 0, 'q'},
                                        {"help", no_argument, 0, 'h'},
                                        {0, 0, 0, 0}};

    /* Pre-scan whether --zoom has an argument (for move/abs) vs flag (for stop) */
    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--zoom") == 0 && i + 1 < argc && argv[i + 1][0] != '-') {
            /* Convert --zoom <val> to --zoom-val <val> in place if it's numeric */
            char *endp = NULL;
            (void)strtof(argv[i + 1], &endp);
            if (endp && endp != argv[i + 1] && *endp == '\0') {
                argv[i] = (char *)"--zoom-val";
            }
        }
    }

    optind = 1;
    int opt;
    while ((opt = getopt_long(argc, argv, "u:p:t:qh", long_opts, NULL)) != -1) {
        switch (opt) {
        case 'u':
            user = optarg;
            break;
        case 'p':
            pass = optarg;
            break;
        case 't':
            timeout_ms = atoi(optarg);
            if (timeout_ms <= 0) timeout_ms = 2000;
            break;
        case 'x':
            pan = strtof(optarg, NULL);
            break;
        case 'y':
            tilt = strtof(optarg, NULL);
            break;
        case 'z':
            stop_zoom = true;
            break;
        case 'Z':
            zoom = strtof(optarg, NULL);
            break;
        case 'P':
            stop_pt = true;
            break;
        case 'q':
            quiet = true;
            break;
        case 'h':
            print_usage("openavx onvif");
            return 0;
        default:
            return 1;
        }
    }

    if (optind + 2 >= argc) {
        oavx_log_write(OAVX_LOG_ERROR, "onvif",
                       "Usage: openavx onvif ptz <ptz_xaddr> <profile_token> <move|abs|stop|preset>");
        return 1;
    }

    const char *ptz_xaddr = argv[optind];
    const char *token = argv[optind + 1];
    const char *action = argv[optind + 2];

    if (quiet) openavx_cli_set_quiet(true);

    int rc = -1;
    if (strcmp(action, "move") == 0) {
        rc = avx_onvif_ptz_continuous_move(ptz_xaddr, token, user, pass, pan, tilt, zoom, timeout_ms);
    } else if (strcmp(action, "abs") == 0) {
        rc = avx_onvif_ptz_absolute_move(ptz_xaddr, token, user, pass, pan, tilt, zoom, timeout_ms);
    } else if (strcmp(action, "stop") == 0) {
        if (!stop_pt && !stop_zoom) {
            stop_pt = true;
            stop_zoom = true;
        }
        rc = avx_onvif_ptz_stop(ptz_xaddr, token, user, pass, stop_pt, stop_zoom, timeout_ms);
    } else if (strcmp(action, "preset") == 0) {
        if (optind + 3 >= argc) {
            oavx_log_write(OAVX_LOG_ERROR, "onvif", "Missing <preset_token> for 'preset' action");
            return 1;
        }
        rc = avx_onvif_ptz_goto_preset(ptz_xaddr, token, user, pass, argv[optind + 3], timeout_ms);
    } else {
        oavx_log_write(OAVX_LOG_ERROR, "onvif", "Unknown PTZ action '%s'", action);
        return 1;
    }

    if (rc != 0) {
        oavx_log_write(OAVX_LOG_ERROR, "onvif", "PTZ '%s' failed", action);
        return 1;
    }
    if (!quiet) {
        printf("PTZ '%s' OK\n", action);
    }
    return 0;
}

int openavx_cmd_onvif(int argc, char **argv) {
    if (argc < 2 || strcmp(argv[1], "-h") == 0 || strcmp(argv[1], "--help") == 0 || strcmp(argv[1], "help") == 0) {
        print_usage(argc > 0 ? argv[0] : "openavx onvif");
        return (argc < 2) ? 1 : 0;
    }

    const char *sub = argv[1];
    int sub_argc = argc - 1;
    char **sub_argv = argv + 1;

    if (strcmp(sub, "discover") == 0) return cmd_discover(sub_argc, sub_argv);
    if (strcmp(sub, "uri") == 0) return cmd_uri(sub_argc, sub_argv);
    if (strcmp(sub, "ptz") == 0) return cmd_ptz(sub_argc, sub_argv);

    oavx_log_write(OAVX_LOG_ERROR, "onvif", "Unknown subcommand '%s'", sub);
    print_usage(argv[0]);
    return 1;
}

static inline float ulaw_to_float(uint8_t u) {
    u = (uint8_t)~u;
    int sign = (u & 0x80) ? -1 : 1;
    int exponent = (u >> 4) & 0x07;
    int mantissa = u & 0x0F;
    int sample = ((mantissa << 3) + 0x84) << exponent;
    sample -= 0x84;
    return (float)(sign * sample) / 32768.0f;
}

static inline float alaw_to_float(uint8_t a) {
    a ^= 0x55;
    int sign = (a & 0x80) ? 1 : -1;
    int exponent = (a >> 4) & 0x07;
    int mantissa = a & 0x0F;
    int sample = (exponent == 0) ? ((mantissa << 4) + 8) : (((mantissa << 4) + 0x108) << (exponent - 1));
    return (float)(sign * sample) / 32768.0f;
}

int openavx_cli_decode_rtsp_audio(const avx_rtsp_audio_frame_t *src, avx_audio_decoder_t **opus_dec, float *pcm_buf,
                                  size_t max_samples, oavx_audio_frame_t *out_af) {
    if (!src || !pcm_buf || !out_af || src->size == 0 || max_samples == 0) return -1;

    if (src->codec == AVX_RTSP_AUDIO_OPUS || src->codec == AVX_RTSP_AUDIO_AAC) {
        bool is_aac = (src->codec == AVX_RTSP_AUDIO_AAC);
        if (!opus_dec || (is_aac ? !avx_audio_codec_has_aac() : !avx_audio_codec_has_opus())) return -1;
        uint32_t fourcc = is_aac ? OAVX_FOURCC_AUDIO_TYPE_AAC : OAVX_FOURCC_AUDIO_TYPE_OPUS;
        uint32_t sr = (src->sample_rate > 0) ? (uint32_t)src->sample_rate : (is_aac ? 44100U : 48000U);
        uint16_t ch = (uint16_t)((src->channels > 0 && src->channels <= 2) ? src->channels : (is_aac ? 1 : 2));
        if (!*opus_dec) {
            *opus_dec = avx_audio_decoder_create((int)sr, (int)ch, fourcc);
            if (!*opus_dec) return -1;
        }
        size_t per_ch_max = max_samples / ch;
        if (per_ch_max == 0) return -1;
        float *planes[2] = {pcm_buf, (ch > 1) ? (pcm_buf + per_ch_max) : NULL};
        int decoded = avx_audio_decoder_decode(*opus_dec, fourcc, src->data, src->size, planes, (int)per_ch_max);
        if (decoded <= 0) return -1;

        memset(out_af, 0, sizeof(*out_af));
        out_af->sample_rate = sr;
        out_af->channels = ch;
        out_af->frames = (uint32_t)decoded;
        out_af->format = OAVX_AUDIO_FMT_FLT_PLANAR;
        out_af->planes[0] = planes[0];
        out_af->planes[1] = planes[1];
        out_af->stride_bytes = (size_t)decoded * sizeof(float);
        out_af->pts_ns = (int64_t)src->rtp_timestamp * 1000000000LL / (int64_t)sr;
        return 0;
    }

    if (src->codec != AVX_RTSP_AUDIO_PCMU && src->codec != AVX_RTSP_AUDIO_PCMA) return -1;

    size_t n = src->size < max_samples ? src->size : max_samples;
    if (src->codec == AVX_RTSP_AUDIO_PCMU) {
        for (size_t i = 0; i < n; ++i)
            pcm_buf[i] = ulaw_to_float(src->data[i]);
    } else {
        for (size_t i = 0; i < n; ++i)
            pcm_buf[i] = alaw_to_float(src->data[i]);
    }

    uint32_t sr = (src->sample_rate > 0) ? (uint32_t)src->sample_rate : 8000U;
    uint16_t ch = (uint16_t)((src->channels > 0 && src->channels <= 2) ? src->channels : 1);
    uint32_t frames = (uint32_t)(n / ch);
    if (frames == 0) return -1;

    memset(out_af, 0, sizeof(*out_af));
    out_af->sample_rate = sr;
    out_af->channels = ch;
    out_af->frames = frames;
    out_af->format = (ch == 1) ? OAVX_AUDIO_FMT_FLT_PLANAR : OAVX_AUDIO_FMT_FLT_INTERLEAVED;
    out_af->planes[0] = pcm_buf;
    out_af->stride_bytes = n * sizeof(float);
    out_af->pts_ns = (int64_t)src->rtp_timestamp * 1000000000LL / (int64_t)sr;
    return 0;
}
