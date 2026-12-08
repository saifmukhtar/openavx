/*
 * SPDX-License-Identifier: AGPL-3.0-or-later WITH Classpath-exception-2.0
 * Copyright (c) 2026 Saif Mukhtar
 *
 * OpenAVX - Open Audio-Video eXchange
 * tools/openavx_test.c - Autonomous system, codec, and loopback diagnostic tool
 */

#define _GNU_SOURCE
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "avx_audio_codec.h"
#include "avx_platform.h"
#include "avx_simd.h"
#include "avx_video_codec.h"
#include "openavx.h"
#include "openavx_cli.h"

#if defined(_WIN32) || defined(__WIN32__) || defined(WIN32)
#include <process.h>
#include <windows.h>
#define getpid_compat() _getpid()
#else
#include <unistd.h>
#define getpid_compat() getpid()
#if defined(__APPLE__) && defined(__MACH__)
#include <sys/sysctl.h>
#endif
#endif

static FILE *s_report_fp = NULL;

static void report_printf(const char *fmt, ...) {
    va_list ap1, ap2;
    va_start(ap1, fmt);
    va_copy(ap2, ap1);
    vprintf(fmt, ap1);
    if (s_report_fp) {
        vfprintf(s_report_fp, fmt, ap2);
    }
    va_end(ap2);
    va_end(ap1);
}

static void print_test_usage(const char *prog) {
    printf("OpenAVX Diagnostic & Self-Test (%s)\n", oavx_version());
    printf("Usage: %s [options]\n\n", prog);
    printf("Options:\n");
    printf("  -o, --out <file>     Save plain-text diagnostic report to <file>\n");
    printf("  -d, --seconds <n>    Loopback/stream test duration in seconds (default: 2, max: 30)\n");
    printf("  -s, --stream <name>  Also probe a live LAN/OBS stream by name\n");
    printf("      --no-loopback    Only run hardware, OS, and codec checks\n");
    printf("  -q, --quiet          Suppress internal library logs\n");
    printf("  -h, --help           Show this help message\n");
}

static void get_cpu_and_ram(int *out_cores, unsigned long long *out_ram_mb) {
    int cores = 0;
    unsigned long long ram_mb = 0;
#if defined(_WIN32) || defined(__WIN32__) || defined(WIN32)
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    cores = (int)si.dwNumberOfProcessors;
    MEMORYSTATUSEX ms;
    ms.dwLength = sizeof(ms);
    if (GlobalMemoryStatusEx(&ms)) {
        ram_mb = (unsigned long long)(ms.ullTotalPhys / (1024ULL * 1024ULL));
    }
#elif defined(__APPLE__) && defined(__MACH__)
    long n = sysconf(_SC_NPROCESSORS_ONLN);
    cores = (n > 0) ? (int)n : 0;
    uint64_t mem = 0;
    size_t len = sizeof(mem);
    if (sysctlbyname("hw.memsize", &mem, &len, NULL, 0) == 0) {
        ram_mb = (unsigned long long)(mem / (1024ULL * 1024ULL));
    }
#else
    long n = sysconf(_SC_NPROCESSORS_ONLN);
    cores = (n > 0) ? (int)n : 0;
    long pages = sysconf(_SC_PHYS_PAGES);
    long psize = sysconf(_SC_PAGESIZE);
    if (pages > 0 && psize > 0) {
        ram_mb = ((unsigned long long)pages * (unsigned long long)psize) / (1024ULL * 1024ULL);
    }
#endif
    *out_cores = cores;
    *out_ram_mb = ram_mb;
}

static void report_video_backends(const char *label, uint32_t fourcc, bool is_encoder) {
    avx_codec_backend_info_t backends[8];
    size_t n = is_encoder ? avx_video_encoder_list_backends(fourcc, backends, 8)
                          : avx_video_decoder_list_backends(fourcc, backends, 8);
    report_printf("    %-6s", label);
    if (n == 0) {
        report_printf(" (none)\n");
        return;
    }
    report_printf("\n");
    for (size_t i = 0; i < n; ++i) {
        report_printf("      %c %-18s (%s, prio=%d)%s\n", backends[i].is_active ? '*' : ' ', backends[i].name,
                      backends[i].is_hardware ? "hw" : "sw", backends[i].priority,
                      backends[i].is_active ? " [active]" : "");
        if (strcmp(backends[i].name, "libavcodec-dlopen") == 0) {
            char cands[8][32];
            bool cand_hw[8];
            size_t nc = avx_video_avcodec_list_candidates(fourcc, is_encoder, cands, cand_hw, 8);
            for (size_t j = 0; j < nc; ++j) {
                bool sub_active = backends[i].is_active && j == 0;
                report_printf("        %c %-16s (%s)%s\n", sub_active ? '*' : '-', cands[j],
                              is_encoder ? (cand_hw[j] ? "hw" : "sw") : "avcodec", sub_active ? " [active]" : "");
            }
        }
    }
}

static bool run_loopback_probe(oavx_context_t *ctx, const char *label, oavx_transport_e transport,
                               uint32_t codec_fourcc, const char *passphrase, int seconds) {
    char stream_name[64];
    char group_name[64];
    int pid = (int)getpid_compat();
    snprintf(stream_name, sizeof(stream_name), "OPENAVX_TEST_%d_%s", pid,
             transport == OAVX_TRANSPORT_RUDP ? "RUDP" : (codec_fourcc ? "CMP" : "SHQ"));
    snprintf(group_name, sizeof(group_name), "openavx_self_test_%d", pid);

    oavx_stream_config_t tx_cfg;
    oavx_stream_config_init(&tx_cfg);
    tx_cfg.name = stream_name;
    tx_cfg.direction = OAVX_DIR_TRANSMIT;
    tx_cfg.color_format = OAVX_COLOR_FORMAT_FASTEST;
    tx_cfg.groups = group_name;
    tx_cfg.transport = transport;
    tx_cfg.video_codec_fourcc = codec_fourcc;
    tx_cfg.passphrase = passphrase;

    oavx_stream_t *tx = oavx_stream_open(ctx, &tx_cfg);
    if (!tx) {
        report_printf("  [FAIL] %-34s (failed to open sender)\n", label);
        return false;
    }

    oavx_discovery_t *disc = oavx_discovery_create(ctx, group_name);
    char endpoint[256] = {0};
    for (int i = 0; i < 50 && endpoint[0] == '\0'; ++i) {
        oavx_discovery_wait(disc, 100);
        oavx_endpoint_t eps[8];
        size_t n_eps = oavx_discovery_get_sources(disc, eps, 8);
        for (size_t k = 0; k < n_eps; ++k) {
            if (eps[k].name && strcmp(eps[k].name, stream_name) == 0 && eps[k].address) {
                snprintf(endpoint, sizeof(endpoint), "%s", eps[k].address);
                break;
            }
        }
    }
    if (disc) oavx_discovery_destroy(disc);

    if (endpoint[0] == '\0') {
        oavx_stream_close(tx);
        report_printf("  [FAIL] %-34s (discovery timeout)\n", label);
        return false;
    }

    oavx_stream_config_t rx_cfg;
    oavx_stream_config_init(&rx_cfg);
    rx_cfg.name = stream_name;
    rx_cfg.endpoint = endpoint;
    rx_cfg.direction = OAVX_DIR_RECEIVE;
    rx_cfg.color_format = OAVX_COLOR_FORMAT_UYVY_BGRA;
    rx_cfg.groups = group_name;
    rx_cfg.transport = transport;
    rx_cfg.passphrase = passphrase;

    oavx_stream_t *rx = oavx_stream_open(ctx, &rx_cfg);
    if (!rx) {
        oavx_stream_close(tx);
        report_printf("  [FAIL] %-34s (failed to open receiver)\n", label);
        return false;
    }

    for (int i = 0; i < 30 && oavx_stream_get_connection_count(tx, 100) < 1; ++i) {
    }

    const uint32_t w = 640, h = 360;
    size_t stride = (size_t)w * 2;
    uint8_t *vbuf = (uint8_t *)calloc(1, stride * h);
    float *abuf = (float *)calloc(1, 1024 * 2 * sizeof(float));
    if (!vbuf || !abuf) {
        free(vbuf);
        free(abuf);
        oavx_stream_close(rx);
        oavx_stream_close(tx);
        report_printf("  [FAIL] %-34s (out of memory)\n", label);
        return false;
    }
    for (uint32_t y = 0; y < h; ++y) {
        for (uint32_t x = 0; x < w; x += 2) {
            size_t idx = (size_t)y * stride + (size_t)x * 2;
            vbuf[idx + 0] = 128;
            vbuf[idx + 1] = (uint8_t)((x + y) & 0xFF);
            vbuf[idx + 2] = 128;
            vbuf[idx + 3] = (uint8_t)((x + y + 1) & 0xFF);
        }
    }

    int64_t t_start = avx_time_ms();
    int64_t t_end = t_start + (int64_t)seconds * 1000;
    int sent_v = 0, recv_v = 0, recv_a = 0;

    while (avx_time_ms() < t_end || sent_v < 20) {
        oavx_video_frame_t vf;
        memset(&vf, 0, sizeof(vf));
        vf.width = w;
        vf.height = h;
        vf.fourcc = OAVX_FOURCC_VIDEO_TYPE_UYVY;
        vf.planes[0] = vbuf;
        vf.strides[0] = stride;
        vf.framerate.num = 30;
        vf.framerate.den = 1;
        vf.pts_ns = (int64_t)sent_v * 33333333LL;
        if (oavx_stream_send_video(tx, &vf) == OAVX_SUCCESS) {
            sent_v++;
        }

        oavx_audio_frame_t af;
        memset(&af, 0, sizeof(af));
        af.sample_rate = 48000;
        af.channels = 2;
        af.frames = 1024;
        af.format = OAVX_AUDIO_FMT_FLT_INTERLEAVED;
        af.planes[0] = abuf;
        af.stride_bytes = 1024 * 2 * sizeof(float);
        af.pts_ns = (int64_t)sent_v * 21333333LL;
        oavx_stream_send_audio(tx, &af);

        for (int p = 0; p < 4; ++p) {
            oavx_video_frame_t rvf;
            oavx_audio_frame_t raf;
            oavx_metadata_frame_t rmf;
            oavx_frame_type_t ft = oavx_stream_receive(rx, &rvf, &raf, &rmf, 5);
            if (ft == OAVX_FRAME_TYPE_VIDEO) {
                recv_v++;
                oavx_stream_release_video(rx, &rvf);
            } else if (ft == OAVX_FRAME_TYPE_AUDIO) {
                recv_a++;
                oavx_stream_release_audio(rx, &raf);
            } else if (ft == OAVX_FRAME_TYPE_METADATA) {
                oavx_stream_release_metadata(rx, &rmf);
            } else {
                break;
            }
        }
        avx_sleep_ms(16);
    }

    for (int p = 0; p < 20; ++p) {
        oavx_video_frame_t rvf;
        oavx_audio_frame_t raf;
        oavx_metadata_frame_t rmf;
        oavx_frame_type_t ft = oavx_stream_receive(rx, &rvf, &raf, &rmf, 20);
        if (ft == OAVX_FRAME_TYPE_VIDEO) {
            recv_v++;
            oavx_stream_release_video(rx, &rvf);
        } else if (ft == OAVX_FRAME_TYPE_AUDIO) {
            recv_a++;
            oavx_stream_release_audio(rx, &raf);
        } else if (ft == OAVX_FRAME_TYPE_METADATA) {
            oavx_stream_release_metadata(rx, &rmf);
        } else {
            break;
        }
    }

    int64_t elapsed_ms = avx_time_ms() - t_start;
    double fps = elapsed_ms > 0 ? ((double)recv_v * 1000.0 / (double)elapsed_ms) : 0.0;
    bool ok = (recv_v > 0 && recv_a > 0);

    report_printf("  [%s] %-34s (sent=%d, recv_v=%d, recv_a=%d, %.1f fps, %lld ms)\n", ok ? "PASS" : "FAIL", label,
                  sent_v, recv_v, recv_a, fps, (long long)elapsed_ms);

    free(vbuf);
    free(abuf);
    oavx_stream_close(rx);
    oavx_stream_close(tx);
    return ok;
}

static bool run_live_stream_probe(oavx_context_t *ctx, const char *target_name, int seconds) {
    oavx_discovery_t *disc = oavx_discovery_create(ctx, NULL);
    char endpoint[256] = {0};
    for (int i = 0; i < 40 && endpoint[0] == '\0'; ++i) {
        oavx_discovery_wait(disc, 100);
        oavx_endpoint_t eps[32];
        size_t n_eps = oavx_discovery_get_sources(disc, eps, 32);
        for (size_t k = 0; k < n_eps; ++k) {
            if (eps[k].name && strstr(eps[k].name, target_name) && eps[k].address) {
                snprintf(endpoint, sizeof(endpoint), "%s", eps[k].address);
                break;
            }
        }
    }
    if (disc) oavx_discovery_destroy(disc);

    if (endpoint[0] == '\0') {
        report_printf("  [FAIL] Live stream '%s' not found on LAN within 4s\n", target_name);
        return false;
    }

    oavx_stream_config_t rx_cfg;
    oavx_stream_config_init(&rx_cfg);
    rx_cfg.name = target_name;
    rx_cfg.endpoint = endpoint;
    rx_cfg.direction = OAVX_DIR_RECEIVE;
    rx_cfg.color_format = OAVX_COLOR_FORMAT_UYVY_BGRA;
    oavx_stream_t *rx = oavx_stream_open(ctx, &rx_cfg);
    if (!rx) {
        report_printf("  [FAIL] Failed to connect to '%s' (%s)\n", target_name, endpoint);
        return false;
    }

    int64_t t_start = avx_time_ms();
    int64_t t_end = t_start + (int64_t)seconds * 1000;
    int recv_v = 0, recv_a = 0;
    uint32_t last_w = 0, last_h = 0;

    while (avx_time_ms() < t_end) {
        oavx_video_frame_t rvf;
        oavx_audio_frame_t raf;
        oavx_metadata_frame_t rmf;
        oavx_frame_type_t ft = oavx_stream_receive(rx, &rvf, &raf, &rmf, 50);
        if (ft == OAVX_FRAME_TYPE_VIDEO) {
            recv_v++;
            last_w = rvf.width;
            last_h = rvf.height;
            oavx_stream_release_video(rx, &rvf);
        } else if (ft == OAVX_FRAME_TYPE_AUDIO) {
            recv_a++;
            oavx_stream_release_audio(rx, &raf);
        } else if (ft == OAVX_FRAME_TYPE_METADATA) {
            oavx_stream_release_metadata(rx, &rmf);
        }
    }

    int64_t elapsed_ms = avx_time_ms() - t_start;
    double fps = elapsed_ms > 0 ? ((double)recv_v * 1000.0 / (double)elapsed_ms) : 0.0;
    bool ok = (recv_v > 0 || recv_a > 0);
    report_printf("  [%s] Live stream '%s' (%s): %ux%u, recv_v=%d (%.1f fps), recv_a=%d\n", ok ? "PASS" : "FAIL",
                  target_name, endpoint, last_w, last_h, recv_v, fps, recv_a);
    oavx_stream_close(rx);
    return ok;
}

int openavx_cmd_test(int argc, char **argv) {
    const char *out_path = NULL;
    const char *live_stream = NULL;
    int seconds = 2;
    bool do_loopback = true;
    bool quiet = false;

    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            print_test_usage(argv[0]);
            return 0;
        } else if ((strcmp(argv[i], "-o") == 0 || strcmp(argv[i], "--out") == 0) && i + 1 < argc) {
            out_path = argv[++i];
        } else if ((strcmp(argv[i], "-d") == 0 || strcmp(argv[i], "--seconds") == 0) && i + 1 < argc) {
            seconds = atoi(argv[++i]);
            if (seconds < 1) seconds = 1;
            if (seconds > 30) seconds = 30;
        } else if ((strcmp(argv[i], "-s") == 0 || strcmp(argv[i], "--stream") == 0) && i + 1 < argc) {
            live_stream = argv[++i];
        } else if (strcmp(argv[i], "--no-loopback") == 0) {
            do_loopback = false;
        } else if (strcmp(argv[i], "-q") == 0 || strcmp(argv[i], "--quiet") == 0) {
            quiet = true;
        } else {
            fprintf(stderr, "error: unknown option: %s\n", argv[i]);
            print_test_usage(argv[0]);
            return 1;
        }
    }

    if (quiet) {
        openavx_cli_set_quiet(true);
    } else {
        oavx_set_log_level(OAVX_LOG_WARN);
    }

    if (out_path) {
        s_report_fp = fopen(out_path, "w");
        if (!s_report_fp) {
            fprintf(stderr, "error: could not open report file '%s' for writing\n", out_path);
            return 1;
        }
    }

    int cores = 0;
    unsigned long long ram_mb = 0;
    get_cpu_and_ram(&cores, &ram_mb);

    report_printf("=== OpenAVX Diagnostic Report (%s) ===\n", oavx_version());
    report_printf("License:   AGPL-3.0-or-later WITH Classpath-exception-2.0\n");
    report_printf("Platform:  %s (%s)\n", AVX_PLATFORM_NAME, AVX_ARCH_NAME);
    report_printf("CPU:       %d logical cores | Validated=%s | SIMD=%s\n", cores,
                  oavx_is_supported_cpu() ? "yes" : "no", avx_simd_get_name());
    if (ram_mb > 0) {
        report_printf("Memory:    %llu MB\n", ram_mb);
    }

    report_printf("\nDetected Codecs [* = active]:\n");
    report_printf("  Video Encoders:\n");
    report_video_backends("H.264:", OAVX_FOURCC_VIDEO_TYPE_H264, true);
    report_video_backends("HEVC:", OAVX_FOURCC_VIDEO_TYPE_HEVC, true);
    report_video_backends("AV1:", OAVX_FOURCC_VIDEO_TYPE_AV01, true);
    report_printf("  Video Decoders:\n");
    report_video_backends("H.264:", OAVX_FOURCC_VIDEO_TYPE_H264, false);
    report_video_backends("HEVC:", OAVX_FOURCC_VIDEO_TYPE_HEVC, false);
    report_video_backends("AV1:", OAVX_FOURCC_VIDEO_TYPE_AV01, false);
    report_printf("  Audio Codecs:\n");
    report_printf("    %c libopus (%s)\n", avx_audio_codec_has_opus() ? '*' : '-',
                  avx_audio_codec_has_opus() ? "loaded" : "absent");
    report_printf("    %c aac     (%s)\n", avx_audio_codec_has_aac() ? '*' : '-',
                  avx_audio_codec_has_aac() ? "loaded" : "absent");

    int passed = 0, failed = 0, skipped = 0;
    oavx_context_t *ctx = oavx_context_create();
    if (!ctx) {
        report_printf("\n[FAIL] Failed to create OpenAVX context\n");
        if (s_report_fp) fclose(s_report_fp);
        s_report_fp = NULL;
        return 1;
    }

    if (do_loopback) {
        report_printf("\nAutonomous Loopback & Discovery Tests (%ds each):\n", seconds);
        if (run_loopback_probe(ctx, "SpeedHQ + Audio (TCP)", OAVX_TRANSPORT_TCP, 0, NULL, seconds)) {
            passed++;
        } else {
            failed++;
        }

        if (run_loopback_probe(ctx, "SpeedHQ + E2EE v2 (RUDP)", OAVX_TRANSPORT_RUDP, 0, "openavx-test-e2ee", seconds)) {
            passed++;
        } else {
            failed++;
        }

        if (avx_video_encoder_has_backend(OAVX_FOURCC_VIDEO_TYPE_H264) &&
            avx_video_decoder_has_backend(OAVX_FOURCC_VIDEO_TYPE_H264)) {
            if (run_loopback_probe(ctx, "H.264 + Audio (TCP)", OAVX_TRANSPORT_TCP, OAVX_FOURCC_VIDEO_TYPE_H264, NULL,
                                   seconds)) {
                passed++;
            } else {
                failed++;
            }
        } else {
            report_printf("  [SKIP] %-34s (no H.264 encoder/decoder backend)\n", "H.264 + Audio (TCP)");
            skipped++;
        }
    }

    if (live_stream) {
        report_printf("\nLive Stream Probe (%ds):\n", seconds);
        if (run_live_stream_probe(ctx, live_stream, seconds)) {
            passed++;
        } else {
            failed++;
        }
    }

    oavx_context_destroy(ctx);
    report_printf("\nSummary: %d passed, %d failed, %d skipped\n", passed, failed, skipped);
    if (out_path) {
        report_printf("Report saved to: %s\n", out_path);
    }

    if (s_report_fp) {
        fclose(s_report_fp);
        s_report_fp = NULL;
    }
    return failed == 0 ? 0 : 1;
}
