/*
 * SPDX-License-Identifier: AGPL-3.0-or-later WITH Classpath-exception-2.0
 * Copyright (c) 2026 Saif Mukhtar
 *
 * OpenAVX - Open Audio-Video eXchange
 * tools/openavx_capture.c - Lightweight screen + system audio capture sender
 */

#define _GNU_SOURCE
#include <errno.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "avx_platform.h"
#include "avx_simd.h"
#include "openavx.h"
#include "openavx_cli.h"

#if defined(__linux__)
#include <pthread.h>
#include <sys/ipc.h>
#include <sys/shm.h>
#include <unistd.h>
#endif

typedef enum openavx_capture_mode {
    OAVX_CAP_MODE_LAN = 0,
    OAVX_CAP_MODE_CLOUD = 1,
} openavx_capture_mode_t;

typedef struct openavx_capture_cfg {
    char stream_name[128];
    int display_index;
    bool audio_enabled;
    openavx_capture_mode_t mode;
    char passphrase[128];
    int fps;
    bool quiet;
} openavx_capture_cfg_t;

static volatile sig_atomic_t g_cap_running = 1;

static void on_cap_signal(int sig) {
    (void)sig;
    g_cap_running = 0;
}

static uint64_t cap_now_ns(void) {
#if defined(_WIN32)
    LARGE_INTEGER freq, cnt;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&cnt);
    return (uint64_t)((cnt.QuadPart * 1000000000ULL) / (uint64_t)freq.QuadPart);
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
#endif
}

static void cap_sleep_us(uint64_t us) {
#if defined(_WIN32)
    DWORD ms = (DWORD)(us / 1000ULL);
    if (ms > 0) Sleep(ms);
#else
    if (us > 0) usleep((useconds_t)us);
#endif
}

static void default_stream_name(char *out, size_t out_sz) {
    char host[96] = {0};
#if defined(__linux__) || defined(__APPLE__)
    if (gethostname(host, sizeof(host) - 1) == 0 && host[0] != '\0') {
        snprintf(out, out_sz, "%s (Screen)", host);
        return;
    }
#endif
    snprintf(out, out_sz, "OpenAVX Capture");
}

static void print_capture_usage(const char *prog) {
    printf("OpenAVX Capture (%s) - Lightweight Screen & Audio Sender\n", oavx_version());
    printf("Usage: %s [options]\n\n", prog);
    printf("Options:\n");
    printf("  --name <name>         Stream name (default: <hostname> (Screen))\n");
    printf("  --display <index>     Display / monitor index (default: 0)\n");
    printf("  --mode <lan|cloud>    lan = SpeedHQ + TCP (default), cloud = H.264 + RUDP\n");
    printf("  --no-audio            Disable system audio capture\n");
    printf("  --passphrase <key>    Optional E2EE passphrase\n");
    printf("  --fps <30|60>         Target capture framerate (default: 60)\n");
    printf("  --quiet               Suppress info logs\n");
    printf("  -h, --help            Show this help\n");
}

#if defined(__linux__)

/* Minimal runtime-loaded X11 / XShm ABI (no compile-time X11 headers required) */
typedef unsigned long oavx_xid_t;
typedef struct {
    oavx_xid_t shmseg;
    int shmid;
    char *shmaddr;
    int readOnly;
} oavx_xshm_seginfo_t;

typedef void *(*fn_XOpenDisplay)(const char *);
typedef int (*fn_XCloseDisplay)(void *);
typedef int (*fn_XScreenCount)(void *);
typedef oavx_xid_t (*fn_XRootWindow)(void *, int);
typedef int (*fn_XDisplayWidth)(void *, int);
typedef int (*fn_XDisplayHeight)(void *, int);
typedef int (*fn_XDefaultDepth)(void *, int);
typedef void *(*fn_XDefaultVisual)(void *, int);
typedef int (*fn_XSync)(void *, int);
typedef int (*fn_XDestroyImage)(void *);
typedef int (*fn_XShmQueryExtension)(void *);
typedef void *(*fn_XShmCreateImage)(void *, void *, unsigned int, int, char *, oavx_xshm_seginfo_t *, unsigned int,
                                    unsigned int);
typedef int (*fn_XShmAttach)(void *, oavx_xshm_seginfo_t *);
typedef int (*fn_XShmDetach)(void *, oavx_xshm_seginfo_t *);
typedef int (*fn_XShmGetImage)(void *, oavx_xid_t, void *, int, int, unsigned long);

/* Minimal runtime-loaded PulseAudio Simple ABI */
typedef struct {
    int format; /* PA_SAMPLE_FLOAT32LE = 5 */
    uint32_t rate;
    uint8_t channels;
} oavx_pa_sample_spec_t;

typedef void *(*fn_pa_simple_new)(const char *server, const char *name, int dir, const char *dev,
                                  const char *stream_name, const oavx_pa_sample_spec_t *ss, const void *map,
                                  const void *attr, int *error);
typedef int (*fn_pa_simple_read)(void *s, void *data, size_t bytes, int *error);
typedef void (*fn_pa_simple_free)(void *s);

typedef struct linux_audio_ctx {
    oavx_stream_t *stream;
    void *pa_lib;
    void *pa_handle;
    fn_pa_simple_read pa_read;
    fn_pa_simple_free pa_free;
    pthread_t thread;
    bool started;
} linux_audio_ctx_t;

static void *linux_audio_thread(void *arg) {
    linux_audio_ctx_t *actx = (linux_audio_ctx_t *)arg;
    const uint32_t frames = 480; /* 10ms @ 48kHz */
    float interleaved[480 * 2];
    float left[480];
    float right[480];
    uint64_t pts_ns = 0;

    while (g_cap_running) {
        int pa_err = 0;
        if (actx->pa_read(actx->pa_handle, interleaved, sizeof(interleaved), &pa_err) < 0) {
            break;
        }
        for (uint32_t i = 0; i < frames; ++i) {
            left[i] = interleaved[i * 2];
            right[i] = interleaved[i * 2 + 1];
        }

        oavx_audio_frame_t af;
        memset(&af, 0, sizeof(af));
        af.sample_rate = 48000;
        af.channels = 2;
        af.frames = frames;
        af.format = OAVX_AUDIO_FMT_FLT_PLANAR;
        af.planes[0] = left;
        af.planes[1] = right;
        af.stride_bytes = frames * sizeof(float);
        af.pts_ns = (int64_t)pts_ns;

        oavx_stream_send_audio(actx->stream, &af);
        pts_ns += 10000000ULL;
    }
    return NULL;
}

static void linux_audio_start(linux_audio_ctx_t *actx, oavx_stream_t *stream) {
    memset(actx, 0, sizeof(*actx));
    actx->stream = stream;
    actx->pa_lib = avx_dlopen("libpulse-simple.so.0");
    if (!actx->pa_lib) {
        oavx_log_write(OAVX_LOG_WARN, "capture", "libpulse-simple.so.0 not found; running video-only");
        return;
    }

    fn_pa_simple_new p_new = (fn_pa_simple_new)avx_dlsym(actx->pa_lib, "pa_simple_new");
    actx->pa_read = (fn_pa_simple_read)avx_dlsym(actx->pa_lib, "pa_simple_read");
    actx->pa_free = (fn_pa_simple_free)avx_dlsym(actx->pa_lib, "pa_simple_free");
    if (!p_new || !actx->pa_read || !actx->pa_free) {
        avx_dlclose(actx->pa_lib);
        actx->pa_lib = NULL;
        return;
    }

    oavx_pa_sample_spec_t ss = {5 /* PA_SAMPLE_FLOAT32LE */, 48000, 2};
    int err = 0;
    /* PA_STREAM_RECORD = 2; "@DEFAULT_MONITOR@" captures system output */
    actx->pa_handle = p_new(NULL, "OpenAVX Capture", 2, "@DEFAULT_MONITOR@", "System Audio", &ss, NULL, NULL, &err);
    if (!actx->pa_handle) {
        oavx_log_write(OAVX_LOG_WARN, "capture", "Audio monitor unavailable (err=%d); running video-only", err);
        avx_dlclose(actx->pa_lib);
        actx->pa_lib = NULL;
        return;
    }

    if (pthread_create(&actx->thread, NULL, linux_audio_thread, actx) == 0) {
        actx->started = true;
    } else {
        actx->pa_free(actx->pa_handle);
        actx->pa_handle = NULL;
        avx_dlclose(actx->pa_lib);
        actx->pa_lib = NULL;
    }
}

static void linux_audio_stop(linux_audio_ctx_t *actx) {
    if (actx->started) {
        pthread_join(actx->thread, NULL);
        actx->started = false;
    }
    if (actx->pa_handle && actx->pa_free) {
        actx->pa_free(actx->pa_handle);
        actx->pa_handle = NULL;
    }
    if (actx->pa_lib) {
        avx_dlclose(actx->pa_lib);
        actx->pa_lib = NULL;
    }
}

static int run_linux_capture(const openavx_capture_cfg_t *cfg) {
    void *x11 = avx_dlopen("libX11.so.6");
    void *xext = avx_dlopen("libXext.so.6");
    if (!x11 || !xext) {
        oavx_log_write(OAVX_LOG_ERROR, "capture", "libX11.so.6 / libXext.so.6 required for Linux X11 capture");
        if (xext) avx_dlclose(xext);
        if (x11) avx_dlclose(x11);
        return 1;
    }

    fn_XOpenDisplay p_XOpenDisplay = (fn_XOpenDisplay)avx_dlsym(x11, "XOpenDisplay");
    fn_XCloseDisplay p_XCloseDisplay = (fn_XCloseDisplay)avx_dlsym(x11, "XCloseDisplay");
    fn_XScreenCount p_XScreenCount = (fn_XScreenCount)avx_dlsym(x11, "XScreenCount");
    fn_XRootWindow p_XRootWindow = (fn_XRootWindow)avx_dlsym(x11, "XRootWindow");
    fn_XDisplayWidth p_XDisplayWidth = (fn_XDisplayWidth)avx_dlsym(x11, "XDisplayWidth");
    fn_XDisplayHeight p_XDisplayHeight = (fn_XDisplayHeight)avx_dlsym(x11, "XDisplayHeight");
    fn_XDefaultDepth p_XDefaultDepth = (fn_XDefaultDepth)avx_dlsym(x11, "XDefaultDepth");
    fn_XDefaultVisual p_XDefaultVisual = (fn_XDefaultVisual)avx_dlsym(x11, "XDefaultVisual");
    fn_XSync p_XSync = (fn_XSync)avx_dlsym(x11, "XSync");
    fn_XDestroyImage p_XDestroyImage = (fn_XDestroyImage)avx_dlsym(x11, "XDestroyImage");

    fn_XShmQueryExtension p_XShmQueryExtension = (fn_XShmQueryExtension)avx_dlsym(xext, "XShmQueryExtension");
    fn_XShmCreateImage p_XShmCreateImage = (fn_XShmCreateImage)avx_dlsym(xext, "XShmCreateImage");
    fn_XShmAttach p_XShmAttach = (fn_XShmAttach)avx_dlsym(xext, "XShmAttach");
    fn_XShmDetach p_XShmDetach = (fn_XShmDetach)avx_dlsym(xext, "XShmDetach");
    fn_XShmGetImage p_XShmGetImage = (fn_XShmGetImage)avx_dlsym(xext, "XShmGetImage");

    if (!p_XOpenDisplay || !p_XCloseDisplay || !p_XScreenCount || !p_XRootWindow || !p_XDisplayWidth ||
        !p_XDisplayHeight || !p_XDefaultDepth || !p_XDefaultVisual || !p_XSync || !p_XDestroyImage ||
        !p_XShmQueryExtension || !p_XShmCreateImage || !p_XShmAttach || !p_XShmDetach || !p_XShmGetImage) {
        oavx_log_write(OAVX_LOG_ERROR, "capture", "Failed to resolve required X11/XShm symbols");
        avx_dlclose(xext);
        avx_dlclose(x11);
        return 1;
    }

    void *dpy = p_XOpenDisplay(NULL);
    if (!dpy) {
        oavx_log_write(OAVX_LOG_ERROR, "capture", "Cannot open X11 DISPLAY (is DISPLAY set?)");
        avx_dlclose(xext);
        avx_dlclose(x11);
        return 1;
    }

    if (!p_XShmQueryExtension(dpy)) {
        oavx_log_write(OAVX_LOG_ERROR, "capture", "X11 MIT-SHM extension not available");
        p_XCloseDisplay(dpy);
        avx_dlclose(xext);
        avx_dlclose(x11);
        return 1;
    }

    int screen_count = p_XScreenCount(dpy);
    int scr = (cfg->display_index >= 0 && cfg->display_index < screen_count) ? cfg->display_index : 0;
    int width = p_XDisplayWidth(dpy, scr);
    int height = p_XDisplayHeight(dpy, scr);
    int depth = p_XDefaultDepth(dpy, scr);
    void *visual = p_XDefaultVisual(dpy, scr);
    oavx_xid_t root = p_XRootWindow(dpy, scr);

    if (width <= 0 || height <= 0) {
        oavx_log_write(OAVX_LOG_ERROR, "capture", "Invalid X11 screen dimensions %dx%d", width, height);
        p_XCloseDisplay(dpy);
        avx_dlclose(xext);
        avx_dlclose(x11);
        return 1;
    }

    oavx_xshm_seginfo_t shminfo;
    memset(&shminfo, 0, sizeof(shminfo));
    shminfo.shmid = -1;
    shminfo.shmaddr = (char *)-1;

    /* ZPixmap = 2 */
    void *ximg = p_XShmCreateImage(dpy, visual, (unsigned int)depth, 2, NULL, &shminfo, (unsigned int)width,
                                   (unsigned int)height);
    if (!ximg) {
        oavx_log_write(OAVX_LOG_ERROR, "capture", "XShmCreateImage failed");
        p_XCloseDisplay(dpy);
        avx_dlclose(xext);
        avx_dlclose(x11);
        return 1;
    }

    size_t bgra_bytes = (size_t)width * (size_t)height * 4;
    shminfo.shmid = shmget(IPC_PRIVATE, bgra_bytes, IPC_CREAT | 0600);
    if (shminfo.shmid < 0) {
        oavx_log_write(OAVX_LOG_ERROR, "capture", "shmget failed (%d)", errno);
        p_XDestroyImage(ximg);
        p_XCloseDisplay(dpy);
        avx_dlclose(xext);
        avx_dlclose(x11);
        return 1;
    }

    shminfo.shmaddr = (char *)shmat(shminfo.shmid, NULL, 0);
    if (shminfo.shmaddr == (char *)-1) {
        shmctl(shminfo.shmid, IPC_RMID, NULL);
        p_XDestroyImage(ximg);
        p_XCloseDisplay(dpy);
        avx_dlclose(xext);
        avx_dlclose(x11);
        return 1;
    }

    /* XImage.data sits after width(4), height(4), xoffset(4), format(4) = offset 16 on 64-bit */
    *((char **)((char *)ximg + 16)) = shminfo.shmaddr;
    shminfo.readOnly = 0;

    if (!p_XShmAttach(dpy, &shminfo)) {
        oavx_log_write(OAVX_LOG_ERROR, "capture", "XShmAttach failed");
        shmdt(shminfo.shmaddr);
        shmctl(shminfo.shmid, IPC_RMID, NULL);
        *((char **)((char *)ximg + 16)) = NULL;
        p_XDestroyImage(ximg);
        p_XCloseDisplay(dpy);
        avx_dlclose(xext);
        avx_dlclose(x11);
        return 1;
    }
    p_XSync(dpy, 0);
    /* Mark segment for auto-removal on detach/exit */
    shmctl(shminfo.shmid, IPC_RMID, NULL);

    oavx_context_t *ctx = oavx_context_create();
    if (!ctx) {
        oavx_log_write(OAVX_LOG_ERROR, "capture", "oavx_context_create failed");
        p_XShmDetach(dpy, &shminfo);
        shmdt(shminfo.shmaddr);
        *((char **)((char *)ximg + 16)) = NULL;
        p_XDestroyImage(ximg);
        p_XCloseDisplay(dpy);
        avx_dlclose(xext);
        avx_dlclose(x11);
        return 1;
    }

    oavx_stream_config_t scfg;
    oavx_stream_config_init(&scfg);
    scfg.name = cfg->stream_name;
    scfg.direction = OAVX_DIR_TRANSMIT;
    scfg.clock_sync = true;
    scfg.passphrase = cfg->passphrase[0] ? cfg->passphrase : NULL;
    if (cfg->mode == OAVX_CAP_MODE_CLOUD) {
        scfg.transport = OAVX_TRANSPORT_RUDP;
        scfg.video_codec_fourcc = OAVX_FOURCC_VIDEO_TYPE_H264;
        scfg.video_bitrate_kbps = 6000;
        scfg.keyframe_interval = (uint32_t)(cfg->fps * 2);
        scfg.color_format = OAVX_COLOR_FORMAT_BGRX_BGRA;
    } else {
        scfg.transport = OAVX_TRANSPORT_TCP;
        scfg.video_codec_fourcc = OAVX_FOURCC_VIDEO_TYPE_SHQ2;
        scfg.color_format = OAVX_COLOR_FORMAT_UYVY_BGRA;
    }

    oavx_stream_t *stream = oavx_stream_open(ctx, &scfg);
    if (!stream) {
        oavx_log_write(OAVX_LOG_ERROR, "capture", "oavx_stream_open failed for '%s'", cfg->stream_name);
        oavx_context_destroy(ctx);
        p_XShmDetach(dpy, &shminfo);
        shmdt(shminfo.shmaddr);
        *((char **)((char *)ximg + 16)) = NULL;
        p_XDestroyImage(ximg);
        p_XCloseDisplay(dpy);
        avx_dlclose(xext);
        avx_dlclose(x11);
        return 1;
    }

    if (cfg->mode == OAVX_CAP_MODE_LAN) {
        oavx_stream_set_video_quality(stream, 90);
        oavx_stream_set_audio_compression(stream, OAVX_AUDIO_COMPRESSION_OFF, 0);
    } else {
        oavx_stream_set_audio_compression(stream, OAVX_AUDIO_COMPRESSION_ADAPTIVE, 128);
    }

    uint8_t *uyvy_buf = NULL;
    if (cfg->mode == OAVX_CAP_MODE_LAN) {
        uyvy_buf = (uint8_t *)malloc((size_t)width * (size_t)height * 2);
        if (!uyvy_buf) {
            oavx_stream_close(stream);
            oavx_context_destroy(ctx);
            p_XShmDetach(dpy, &shminfo);
            shmdt(shminfo.shmaddr);
            *((char **)((char *)ximg + 16)) = NULL;
            p_XDestroyImage(ximg);
            p_XCloseDisplay(dpy);
            avx_dlclose(xext);
            avx_dlclose(x11);
            return 1;
        }
    }

    openavx_cli_header("capture");
    openavx_cli_kv("Stream", "%s", cfg->stream_name);
    openavx_cli_kv("Display", "X11 screen %d (%dx%d @ %dfps)", scr, width, height, cfg->fps);
    openavx_cli_kv("Mode", "%s", cfg->mode == OAVX_CAP_MODE_CLOUD ? "Cloud (H.264 + RUDP)" : "LAN (SpeedHQ + TCP)");
    openavx_cli_kv("Audio", "%s", cfg->audio_enabled ? "System Monitor (48kHz stereo)" : "Disabled");
    openavx_cli_kv("E2EE", "%s", cfg->passphrase[0] ? "Enabled" : "Disabled");

    linux_audio_ctx_t actx;
    memset(&actx, 0, sizeof(actx));
    if (cfg->audio_enabled) {
        linux_audio_start(&actx, stream);
    }

    uint64_t frame_interval_ns = 1000000000ULL / (uint64_t)cfg->fps;
    uint64_t start_ns = cap_now_ns();
    uint64_t frame_idx = 0;

    while (g_cap_running) {
        uint64_t target_ns = start_ns + frame_idx * frame_interval_ns;
        uint64_t now_ns = cap_now_ns();
        if (target_ns > now_ns) {
            cap_sleep_us((target_ns - now_ns) / 1000ULL);
        }

        if (!p_XShmGetImage(dpy, root, ximg, 0, 0, ~0UL)) {
            cap_sleep_us(5000);
            continue;
        }

        oavx_video_frame_t vf;
        memset(&vf, 0, sizeof(vf));
        vf.width = (uint32_t)width;
        vf.height = (uint32_t)height;
        vf.scan_type = OAVX_SCAN_PROGRESSIVE;
        vf.framerate.num = (uint32_t)cfg->fps;
        vf.framerate.den = 1;
        vf.pts_ns = (int64_t)(frame_idx * frame_interval_ns);

        if (cfg->mode == OAVX_CAP_MODE_LAN && uyvy_buf) {
            avx_simd_bgra_to_uyvy((const uint8_t *)shminfo.shmaddr, uyvy_buf, width, height);
            vf.fourcc = OAVX_FOURCC_VIDEO_TYPE_UYVY;
            vf.planes[0] = uyvy_buf;
            vf.strides[0] = (size_t)width * 2;
        } else {
            vf.fourcc = OAVX_FOURCC_VIDEO_TYPE_BGRA;
            vf.planes[0] = (uint8_t *)shminfo.shmaddr;
            vf.strides[0] = (size_t)width * 4;
        }

        oavx_stream_send_video(stream, &vf);
        frame_idx++;
    }

    if (cfg->audio_enabled) {
        linux_audio_stop(&actx);
    }
    free(uyvy_buf);
    oavx_stream_close(stream);
    oavx_context_destroy(ctx);

    p_XShmDetach(dpy, &shminfo);
    shmdt(shminfo.shmaddr);
    *((char **)((char *)ximg + 16)) = NULL;
    p_XDestroyImage(ximg);
    p_XCloseDisplay(dpy);
    avx_dlclose(xext);
    avx_dlclose(x11);
    return 0;
}

#endif /* __linux__ */

int openavx_cmd_capture(int argc, char **argv) {
    openavx_capture_cfg_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    default_stream_name(cfg.stream_name, sizeof(cfg.stream_name));
    cfg.display_index = 0;
    cfg.audio_enabled = true;
    cfg.mode = OAVX_CAP_MODE_LAN;
    cfg.fps = 60;

    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            print_capture_usage(argv[0]);
            return 0;
        } else if (strcmp(argv[i], "--name") == 0 && i + 1 < argc) {
            snprintf(cfg.stream_name, sizeof(cfg.stream_name), "%s", argv[++i]);
        } else if (strcmp(argv[i], "--display") == 0 && i + 1 < argc) {
            cfg.display_index = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--mode") == 0 && i + 1 < argc) {
            const char *m = argv[++i];
            if (strcmp(m, "cloud") == 0 || strcmp(m, "wan") == 0) {
                cfg.mode = OAVX_CAP_MODE_CLOUD;
            } else {
                cfg.mode = OAVX_CAP_MODE_LAN;
            }
        } else if (strcmp(argv[i], "--no-audio") == 0) {
            cfg.audio_enabled = false;
        } else if (strcmp(argv[i], "--passphrase") == 0 && i + 1 < argc) {
            snprintf(cfg.passphrase, sizeof(cfg.passphrase), "%s", argv[++i]);
        } else if (strcmp(argv[i], "--fps") == 0 && i + 1 < argc) {
            cfg.fps = atoi(argv[++i]);
            if (cfg.fps <= 0 || cfg.fps > 240) cfg.fps = 60;
        } else if (strcmp(argv[i], "--quiet") == 0) {
            cfg.quiet = true;
            openavx_cli_set_quiet(true);
        } else {
            oavx_log_write(OAVX_LOG_ERROR, "capture", "Unknown option '%s'", argv[i]);
            print_capture_usage(argv[0]);
            return 1;
        }
    }

    g_cap_running = 1;
    signal(SIGINT, on_cap_signal);
    signal(SIGTERM, on_cap_signal);

#if defined(__linux__)
    return run_linux_capture(&cfg);
#else
    oavx_log_write(OAVX_LOG_ERROR, "capture", "Capture backend for this OS is not yet implemented (Step 2/3)");
    return 1;
#endif
}
