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
#include "openavx_capture_color.h"
#include "openavx_cli.h"

#if defined(_WIN32)
#ifndef COBJMACROS
#define COBJMACROS
#endif
#include <audioclient.h>
#include <d3d11.h>
#include <d3d11_1.h>
#include <dxgi1_6.h>
#include <mmdeviceapi.h>
#include <shellapi.h>
#include <wchar.h>
#elif defined(__linux__)
#include <poll.h>
#include <pthread.h>
#include <sys/ipc.h>
#include <sys/shm.h>
#include <unistd.h>
#include <pipewire/pipewire.h>
#include <spa/param/video/raw.h>
#include <spa/param/video/raw-utils.h>
#include <spa/pod/builder.h>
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
    bool tray;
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
#if defined(_WIN32) || defined(__linux__) || defined(__APPLE__)
    if (gethostname(host, (int)(sizeof(host) - 1)) == 0 && host[0] != '\0') {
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
#if defined(_WIN32) || defined(__APPLE__)
    printf("  --tray                Run with system tray / menu bar icon\n");
#endif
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

static int run_linux_wayland_capture(const openavx_capture_cfg_t *cfg);

/* ========================================================================= */
/* Linux Wayland ScreenCast (xdg-desktop-portal over D-Bus + PipeWire)       */
/* ========================================================================= */

#define OAVX_DBUS_BUS_SESSION 0
#define OAVX_DBUS_TYPE_INVALID 0
#define OAVX_DBUS_TYPE_BOOLEAN 'b'
#define OAVX_DBUS_TYPE_UINT32 'u'
#define OAVX_DBUS_TYPE_STRING 's'
#define OAVX_DBUS_TYPE_OBJECT_PATH 'o'
#define OAVX_DBUS_TYPE_UNIX_FD 'h'
#define OAVX_DBUS_TYPE_ARRAY 'a'
#define OAVX_DBUS_TYPE_VARIANT 'v'
#define OAVX_DBUS_TYPE_STRUCT 'r'
#define OAVX_DBUS_TYPE_DICT_ENTRY 'e'

typedef struct oavx_dbus_error {
    const char *name;
    const char *message;
    unsigned char pad[48];
} oavx_dbus_error_t;

typedef struct oavx_dbus_iter {
    unsigned char raw[128];
} oavx_dbus_iter_t;

typedef struct oavx_dbus_api {
    void *lib;
    void (*error_init)(oavx_dbus_error_t *err);
    void (*error_free)(oavx_dbus_error_t *err);
    int (*error_is_set)(const oavx_dbus_error_t *err);
    void *(*bus_get)(int type, oavx_dbus_error_t *err);
    const char *(*bus_get_unique_name)(void *conn);
    void (*bus_add_match)(void *conn, const char *rule, oavx_dbus_error_t *err);
    void (*connection_unref)(void *conn);
    int (*connection_read_write_dispatch)(void *conn, int timeout_ms);
    void *(*connection_pop_message)(void *conn);
    void *(*connection_send_with_reply_and_block)(void *conn, void *msg, int timeout_ms, oavx_dbus_error_t *err);
    void (*connection_flush)(void *conn);
    void *(*message_new_method_call)(const char *dest, const char *path, const char *iface, const char *method);
    void (*message_unref)(void *msg);
    int (*message_is_signal)(void *msg, const char *iface, const char *signal_name);
    const char *(*message_get_path)(void *msg);
    int (*message_iter_init)(void *msg, oavx_dbus_iter_t *iter);
    void (*message_iter_init_append)(void *msg, oavx_dbus_iter_t *iter);
    int (*message_iter_next)(oavx_dbus_iter_t *iter);
    int (*message_iter_get_arg_type)(oavx_dbus_iter_t *iter);
    void (*message_iter_get_basic)(oavx_dbus_iter_t *iter, void *val);
    void (*message_iter_recurse)(oavx_dbus_iter_t *iter, oavx_dbus_iter_t *sub);
    int (*message_iter_append_basic)(oavx_dbus_iter_t *iter, int type, const void *val);
    int (*message_iter_open_container)(oavx_dbus_iter_t *iter, int type, const char *sig, oavx_dbus_iter_t *sub);
    int (*message_iter_close_container)(oavx_dbus_iter_t *iter, oavx_dbus_iter_t *sub);
} oavx_dbus_api_t;

typedef struct oavx_pw_cap_api {
    void *lib;
    void (*pw_init)(int *argc, char **argv[]);
    void (*pw_deinit)(void);
    struct pw_thread_loop *(*pw_thread_loop_new)(const char *name, const struct spa_dict *props);
    void (*pw_thread_loop_destroy)(struct pw_thread_loop *loop);
    struct pw_loop *(*pw_thread_loop_get_loop)(struct pw_thread_loop *loop);
    int (*pw_thread_loop_start)(struct pw_thread_loop *loop);
    void (*pw_thread_loop_stop)(struct pw_thread_loop *loop);
    struct pw_context *(*pw_context_new)(struct pw_loop *main_loop, struct pw_properties *props, size_t user_data_size);
    void (*pw_context_destroy)(struct pw_context *context);
    struct pw_core *(*pw_context_connect_fd)(struct pw_context *context, int fd, struct pw_properties *props,
                                             size_t user_data_size);
    int (*pw_core_disconnect)(struct pw_core *core);
    struct pw_properties *(*pw_properties_new)(const char *key, ...);
    struct pw_stream *(*pw_stream_new)(struct pw_core *core, const char *name, struct pw_properties *props);
    void (*pw_stream_add_listener)(struct pw_stream *stream, struct spa_hook *listener,
                                   const struct pw_stream_events *events, void *data);
    void (*pw_stream_destroy)(struct pw_stream *stream);
    int (*pw_stream_connect)(struct pw_stream *stream, enum pw_direction direction, uint32_t target_id,
                             enum pw_stream_flags flags, const struct spa_pod **params, uint32_t n_params);
    struct pw_buffer *(*pw_stream_dequeue_buffer)(struct pw_stream *stream);
    int (*pw_stream_queue_buffer)(struct pw_stream *stream, struct pw_buffer *buffer);
} oavx_pw_cap_api_t;

static bool load_dbus_api(oavx_dbus_api_t *d) {
    memset(d, 0, sizeof(*d));
    d->lib = avx_dlopen("libdbus-1.so.3");
    if (!d->lib) d->lib = avx_dlopen("libdbus-1.so");
    if (!d->lib) return false;

#define DBUS_SYM(field, sym)                                                                                           \
    do {                                                                                                               \
        d->field = avx_dlsym(d->lib, #sym);                                                                            \
        if (!d->field) {                                                                                               \
            avx_dlclose(d->lib);                                                                                       \
            d->lib = NULL;                                                                                             \
            return false;                                                                                              \
        }                                                                                                              \
    } while (0)

    DBUS_SYM(error_init, dbus_error_init);
    DBUS_SYM(error_free, dbus_error_free);
    DBUS_SYM(error_is_set, dbus_error_is_set);
    DBUS_SYM(bus_get, dbus_bus_get);
    DBUS_SYM(bus_get_unique_name, dbus_bus_get_unique_name);
    DBUS_SYM(bus_add_match, dbus_bus_add_match);
    DBUS_SYM(connection_unref, dbus_connection_unref);
    DBUS_SYM(connection_read_write_dispatch, dbus_connection_read_write_dispatch);
    DBUS_SYM(connection_pop_message, dbus_connection_pop_message);
    DBUS_SYM(connection_send_with_reply_and_block, dbus_connection_send_with_reply_and_block);
    DBUS_SYM(connection_flush, dbus_connection_flush);
    DBUS_SYM(message_new_method_call, dbus_message_new_method_call);
    DBUS_SYM(message_unref, dbus_message_unref);
    DBUS_SYM(message_is_signal, dbus_message_is_signal);
    DBUS_SYM(message_get_path, dbus_message_get_path);
    DBUS_SYM(message_iter_init, dbus_message_iter_init);
    DBUS_SYM(message_iter_init_append, dbus_message_iter_init_append);
    DBUS_SYM(message_iter_next, dbus_message_iter_next);
    DBUS_SYM(message_iter_get_arg_type, dbus_message_iter_get_arg_type);
    DBUS_SYM(message_iter_get_basic, dbus_message_iter_get_basic);
    DBUS_SYM(message_iter_recurse, dbus_message_iter_recurse);
    DBUS_SYM(message_iter_append_basic, dbus_message_iter_append_basic);
    DBUS_SYM(message_iter_open_container, dbus_message_iter_open_container);
    DBUS_SYM(message_iter_close_container, dbus_message_iter_close_container);
#undef DBUS_SYM
    return true;
}

static bool load_pw_cap_api(oavx_pw_cap_api_t *p) {
    memset(p, 0, sizeof(*p));
    p->lib = avx_dlopen("libpipewire-0.3.so.0");
    if (!p->lib) p->lib = avx_dlopen("libpipewire-0.3.so");
    if (!p->lib) return false;

#define PW_SYM(sym)                                                                                                    \
    do {                                                                                                               \
        p->sym = avx_dlsym(p->lib, #sym);                                                                              \
        if (!p->sym) {                                                                                                 \
            avx_dlclose(p->lib);                                                                                       \
            p->lib = NULL;                                                                                             \
            return false;                                                                                              \
        }                                                                                                              \
    } while (0)

    PW_SYM(pw_init);
    PW_SYM(pw_deinit);
    PW_SYM(pw_thread_loop_new);
    PW_SYM(pw_thread_loop_destroy);
    PW_SYM(pw_thread_loop_get_loop);
    PW_SYM(pw_thread_loop_start);
    PW_SYM(pw_thread_loop_stop);
    PW_SYM(pw_context_new);
    PW_SYM(pw_context_destroy);
    PW_SYM(pw_context_connect_fd);
    PW_SYM(pw_core_disconnect);
    PW_SYM(pw_properties_new);
    PW_SYM(pw_stream_new);
    PW_SYM(pw_stream_add_listener);
    PW_SYM(pw_stream_destroy);
    PW_SYM(pw_stream_connect);
    PW_SYM(pw_stream_dequeue_buffer);
    PW_SYM(pw_stream_queue_buffer);
#undef PW_SYM
    return true;
}

static void dbus_dict_add_sv(const oavx_dbus_api_t *d, oavx_dbus_iter_t *dict, const char *key, int val_type,
                             const char *sig, const void *val_ptr) {
    oavx_dbus_iter_t entry, var;
    d->message_iter_open_container(dict, OAVX_DBUS_TYPE_DICT_ENTRY, NULL, &entry);
    d->message_iter_append_basic(&entry, OAVX_DBUS_TYPE_STRING, &key);
    d->message_iter_open_container(&entry, OAVX_DBUS_TYPE_VARIANT, sig, &var);
    d->message_iter_append_basic(&var, val_type, val_ptr);
    d->message_iter_close_container(&entry, &var);
    d->message_iter_close_container(dict, &entry);
}

static bool portal_wait_response(const oavx_dbus_api_t *d, void *conn, const char *req_path, uint32_t *out_code,
                                 char *out_session, size_t session_sz, uint32_t *out_node_id) {
    int64_t deadline = (int64_t)cap_now_ns() + 30000000000LL; /* 30s for user permission prompt */
    while (g_cap_running && (int64_t)cap_now_ns() < deadline) {
        d->connection_read_write_dispatch(conn, 100);
        void *msg = NULL;
        while ((msg = d->connection_pop_message(conn)) != NULL) {
            if (d->message_is_signal(msg, "org.freedesktop.portal.Request", "Response")) {
                const char *p = d->message_get_path(msg);
                if (p && strcmp(p, req_path) == 0) {
                    oavx_dbus_iter_t it;
                    if (d->message_iter_init(msg, &it) &&
                        d->message_iter_get_arg_type(&it) == OAVX_DBUS_TYPE_UINT32) {
                        uint32_t code = 1;
                        d->message_iter_get_basic(&it, &code);
                        if (out_code) *out_code = code;
                        if (code == 0 && d->message_iter_next(&it) &&
                            d->message_iter_get_arg_type(&it) == OAVX_DBUS_TYPE_ARRAY) {
                            oavx_dbus_iter_t arr;
                            d->message_iter_recurse(&it, &arr);
                            while (d->message_iter_get_arg_type(&arr) == OAVX_DBUS_TYPE_DICT_ENTRY) {
                                oavx_dbus_iter_t entry, var;
                                const char *k = NULL;
                                d->message_iter_recurse(&arr, &entry);
                                if (d->message_iter_get_arg_type(&entry) == OAVX_DBUS_TYPE_STRING) {
                                    d->message_iter_get_basic(&entry, &k);
                                    if (k && d->message_iter_next(&entry) &&
                                        d->message_iter_get_arg_type(&entry) == OAVX_DBUS_TYPE_VARIANT) {
                                        d->message_iter_recurse(&entry, &var);
                                        if (out_session && strcmp(k, "session_handle") == 0 &&
                                            d->message_iter_get_arg_type(&var) == OAVX_DBUS_TYPE_STRING) {
                                            const char *sh = NULL;
                                            d->message_iter_get_basic(&var, &sh);
                                            if (sh) snprintf(out_session, session_sz, "%s", sh);
                                        } else if (out_node_id && strcmp(k, "streams") == 0 &&
                                                   d->message_iter_get_arg_type(&var) == OAVX_DBUS_TYPE_ARRAY) {
                                            oavx_dbus_iter_t streams, st;
                                            d->message_iter_recurse(&var, &streams);
                                            if (d->message_iter_get_arg_type(&streams) == OAVX_DBUS_TYPE_STRUCT) {
                                                d->message_iter_recurse(&streams, &st);
                                                if (d->message_iter_get_arg_type(&st) == OAVX_DBUS_TYPE_UINT32) {
                                                    d->message_iter_get_basic(&st, out_node_id);
                                                }
                                            }
                                        }
                                    }
                                }
                                d->message_iter_next(&arr);
                            }
                        }
                        d->message_unref(msg);
                        return true;
                    }
                }
            }
            d->message_unref(msg);
        }
    }
    return false;
}

typedef struct wayland_pw_state {
    const oavx_pw_cap_api_t *pw;
    const openavx_capture_cfg_t *cfg;
    oavx_stream_t *stream;
    struct pw_stream *pw_stream;
    struct spa_hook listener;
    struct spa_video_info_raw raw_info;
    bool has_format;
    bool switched_10bit_codec;
    uint8_t *uyvy_buf;
    size_t uyvy_cap;
    uint8_t *p216_buf;
    size_t p216_cap;
    uint64_t frame_idx;
    bool banner_printed;
} wayland_pw_state_t;

static void on_pw_cap_param_changed(void *userdata, uint32_t id, const struct spa_pod *param) {
    wayland_pw_state_t *st = (wayland_pw_state_t *)userdata;
    if (!param || id != SPA_PARAM_Format) return;
    if (spa_format_video_raw_parse(param, &st->raw_info) < 0) return;
    st->has_format = true;
    if (st->raw_info.format == SPA_VIDEO_FORMAT_P010_10LE && !st->switched_10bit_codec && st->stream) {
        uint32_t br_kbps = (st->cfg->mode == OAVX_CAP_MODE_CLOUD) ? 6000U : 25000U;
        oavx_stream_set_video_compression(st->stream, OAVX_FOURCC_VIDEO_TYPE_HEVC, br_kbps);
        st->switched_10bit_codec = true;
    }
    if (!st->banner_printed && st->raw_info.size.width > 0 && st->raw_info.size.height > 0) {
        int fps_num = st->raw_info.framerate.num > 0 ? (int)st->raw_info.framerate.num : st->cfg->fps;
        int fps_den = st->raw_info.framerate.denom > 0 ? (int)st->raw_info.framerate.denom : 1;
        openavx_cli_kv("Display", "Wayland PipeWire (%ux%u @ %d/%d fps)", st->raw_info.size.width,
                       st->raw_info.size.height, fps_num, fps_den);
        st->banner_printed = true;
    }
}

static void on_pw_cap_process(void *userdata) {
    wayland_pw_state_t *st = (wayland_pw_state_t *)userdata;
    if (!st || !st->pw_stream || !st->has_format || !g_cap_running) return;

    struct pw_buffer *b = st->pw->pw_stream_dequeue_buffer(st->pw_stream);
    if (!b) return;

    struct spa_buffer *buf = b->buffer;
    if (!buf || buf->n_datas < 1 || !buf->datas[0].data) {
        st->pw->pw_stream_queue_buffer(st->pw_stream, b);
        return;
    }

    uint32_t w = st->raw_info.size.width;
    uint32_t h = st->raw_info.size.height;
    uint32_t fmt = st->raw_info.format;
    int32_t stride = buf->datas[0].chunk ? buf->datas[0].chunk->stride : 0;
    uint32_t offset = buf->datas[0].chunk ? buf->datas[0].chunk->offset : 0;
    uint32_t size = buf->datas[0].chunk ? buf->datas[0].chunk->size : 0;
    const uint8_t *src = (const uint8_t *)buf->datas[0].data + offset;

    if (w > 0 && h > 0 && size > 0 && stride > 0) {
        oavx_video_frame_t vf;
        memset(&vf, 0, sizeof(vf));
        vf.width = w;
        vf.height = h;
        vf.scan_type = OAVX_SCAN_PROGRESSIVE;
        vf.framerate.num = st->raw_info.framerate.num > 0 ? st->raw_info.framerate.num : (uint32_t)st->cfg->fps;
        vf.framerate.den = st->raw_info.framerate.denom > 0 ? st->raw_info.framerate.denom : 1U;
        vf.pts_ns = (int64_t)cap_now_ns();
        oavx_capture_color_from_spa(st->raw_info.transfer_function, st->raw_info.color_matrix,
                                    st->raw_info.color_primaries, &vf.color_transfer, &vf.color_matrix,
                                    &vf.color_primaries);

        bool is_bgra = (fmt == SPA_VIDEO_FORMAT_BGRx || fmt == SPA_VIDEO_FORMAT_BGRA);
        bool is_rgba = (fmt == SPA_VIDEO_FORMAT_RGBx || fmt == SPA_VIDEO_FORMAT_RGBA);

        if (st->cfg->mode == OAVX_CAP_MODE_LAN && is_bgra && (size_t)stride == (size_t)w * 4U) {
            size_t need = (size_t)w * (size_t)h * 2U;
            if (st->uyvy_cap < need) {
                uint8_t *nb = (uint8_t *)realloc(st->uyvy_buf, need);
                if (nb) {
                    st->uyvy_buf = nb;
                    st->uyvy_cap = need;
                }
            }
            if (st->uyvy_buf && st->uyvy_cap >= need) {
                avx_simd_bgra_to_uyvy(src, st->uyvy_buf, (int)w, (int)h);
                vf.fourcc = OAVX_FOURCC_VIDEO_TYPE_UYVY;
                vf.planes[0] = st->uyvy_buf;
                vf.strides[0] = (size_t)w * 2U;
                oavx_stream_send_video(st->stream, &vf);
                st->frame_idx++;
            }
        } else if (is_bgra || is_rgba) {
            vf.fourcc = is_bgra ? OAVX_FOURCC_VIDEO_TYPE_BGRA : OAVX_FOURCC_VIDEO_TYPE_RGBA;
            vf.planes[0] = (uint8_t *)src;
            vf.strides[0] = (size_t)stride;
            oavx_stream_send_video(st->stream, &vf);
            st->frame_idx++;
        } else if (fmt == SPA_VIDEO_FORMAT_NV12) {
            vf.fourcc = OAVX_FOURCC_VIDEO_TYPE_NV12;
            vf.planes[0] = (uint8_t *)src;
            vf.strides[0] = (size_t)stride;
            vf.planes[1] = (uint8_t *)(src + (size_t)stride * h);
            vf.strides[1] = (size_t)stride;
            oavx_stream_send_video(st->stream, &vf);
            st->frame_idx++;
        } else if (fmt == SPA_VIDEO_FORMAT_P010_10LE) {
            size_t need = (size_t)w * (size_t)h * 4U;
            if (st->p216_cap < need) {
                uint8_t *nb = (uint8_t *)realloc(st->p216_buf, need);
                if (nb) {
                    st->p216_buf = nb;
                    st->p216_cap = need;
                }
            }
            if (st->p216_buf && st->p216_cap >= need) {
                const uint8_t *src_uv = src + (size_t)stride * h;
                oavx_capture_p010_to_p216(src, (size_t)stride, src_uv, (size_t)stride, st->p216_buf, w, h);
                vf.fourcc = OAVX_FOURCC_VIDEO_TYPE_P216;
                vf.planes[0] = st->p216_buf;
                vf.planes[1] = st->p216_buf + (size_t)w * (size_t)h * 2U;
                vf.strides[0] = (size_t)w * 2U;
                vf.strides[1] = (size_t)w * 2U;
                oavx_stream_send_video(st->stream, &vf);
                st->frame_idx++;
            }
        }
    }

    st->pw->pw_stream_queue_buffer(st->pw_stream, b);
}

static int run_linux_wayland_capture(const openavx_capture_cfg_t *cfg) {
    oavx_dbus_api_t d;
    oavx_pw_cap_api_t pw;
    if (!load_dbus_api(&d)) return -1;
    if (!load_pw_cap_api(&pw)) {
        avx_dlclose(d.lib);
        return -1;
    }

    oavx_dbus_error_t err;
    d.error_init(&err);
    void *conn = d.bus_get(OAVX_DBUS_BUS_SESSION, &err);
    if (!conn || d.error_is_set(&err)) {
        if (d.error_is_set(&err)) d.error_free(&err);
        if (conn) d.connection_unref(conn);
        avx_dlclose(pw.lib);
        avx_dlclose(d.lib);
        return -1;
    }

    const char *uniq = d.bus_get_unique_name(conn);
    char sender_tok[128] = {0};
    if (uniq) {
        size_t j = 0;
        for (size_t i = 0; uniq[i] && j + 1 < sizeof(sender_tok); ++i) {
            if (uniq[i] == ':') continue;
            sender_tok[j++] = (uniq[i] == '.') ? '_' : uniq[i];
        }
    }

    d.bus_add_match(conn, "type='signal',interface='org.freedesktop.portal.Request',member='Response'", &err);
    if (d.error_is_set(&err)) d.error_free(&err);

    char session_handle[256] = {0};
    uint32_t node_id = 0;
    int pw_fd = -1;
    unsigned int pid_val = (unsigned int)getpid();

    /* 1. CreateSession */
    {
        char htok[64], stok[64], req_path[320];
        snprintf(htok, sizeof(htok), "oavx_cs_%u", pid_val);
        snprintf(stok, sizeof(stok), "oavx_sess_%u", pid_val);
        snprintf(req_path, sizeof(req_path), "/org/freedesktop/portal/desktop/request/%s/%s", sender_tok, htok);

        void *msg = d.message_new_method_call("org.freedesktop.portal.Desktop", "/org/freedesktop/portal/desktop",
                                              "org.freedesktop.portal.ScreenCast", "CreateSession");
        if (!msg) goto portal_fail;
        oavx_dbus_iter_t it, dict;
        d.message_iter_init_append(msg, &it);
        d.message_iter_open_container(&it, OAVX_DBUS_TYPE_ARRAY, "{sv}", &dict);
        const char *ht_p = htok, *st_p = stok;
        dbus_dict_add_sv(&d, &dict, "handle_token", OAVX_DBUS_TYPE_STRING, "s", &ht_p);
        dbus_dict_add_sv(&d, &dict, "session_handle_token", OAVX_DBUS_TYPE_STRING, "s", &st_p);
        d.message_iter_close_container(&it, &dict);

        void *rep = d.connection_send_with_reply_and_block(conn, msg, 10000, &err);
        d.message_unref(msg);
        if (!rep || d.error_is_set(&err)) {
            if (d.error_is_set(&err)) d.error_free(&err);
            if (rep) d.message_unref(rep);
            goto portal_fail;
        }
        oavx_dbus_iter_t rit;
        if (d.message_iter_init(rep, &rit) && d.message_iter_get_arg_type(&rit) == OAVX_DBUS_TYPE_OBJECT_PATH) {
            const char *rp = NULL;
            d.message_iter_get_basic(&rit, &rp);
            if (rp) snprintf(req_path, sizeof(req_path), "%s", rp);
        }
        d.message_unref(rep);

        uint32_t code = 1;
        if (!portal_wait_response(&d, conn, req_path, &code, session_handle, sizeof(session_handle), NULL) ||
            code != 0 || !session_handle[0]) {
            goto portal_fail;
        }
    }

    /* 2. SelectSources (Monitor = 1, Embedded Cursor = 2) */
    {
        char htok[64], req_path[320];
        snprintf(htok, sizeof(htok), "oavx_ss_%u", pid_val);
        snprintf(req_path, sizeof(req_path), "/org/freedesktop/portal/desktop/request/%s/%s", sender_tok, htok);

        void *msg = d.message_new_method_call("org.freedesktop.portal.Desktop", "/org/freedesktop/portal/desktop",
                                              "org.freedesktop.portal.ScreenCast", "SelectSources");
        if (!msg) goto portal_fail;
        oavx_dbus_iter_t it, dict;
        d.message_iter_init_append(msg, &it);
        const char *sh_p = session_handle, *ht_p = htok;
        uint32_t src_types = 1;
        uint32_t cursor_mode = 2;
        uint32_t multiple = 0;
        d.message_iter_append_basic(&it, OAVX_DBUS_TYPE_OBJECT_PATH, &sh_p);
        d.message_iter_open_container(&it, OAVX_DBUS_TYPE_ARRAY, "{sv}", &dict);
        dbus_dict_add_sv(&d, &dict, "handle_token", OAVX_DBUS_TYPE_STRING, "s", &ht_p);
        dbus_dict_add_sv(&d, &dict, "types", OAVX_DBUS_TYPE_UINT32, "u", &src_types);
        dbus_dict_add_sv(&d, &dict, "multiple", OAVX_DBUS_TYPE_BOOLEAN, "b", &multiple);
        dbus_dict_add_sv(&d, &dict, "cursor_mode", OAVX_DBUS_TYPE_UINT32, "u", &cursor_mode);
        d.message_iter_close_container(&it, &dict);

        void *rep = d.connection_send_with_reply_and_block(conn, msg, 10000, &err);
        d.message_unref(msg);
        if (!rep || d.error_is_set(&err)) {
            if (d.error_is_set(&err)) d.error_free(&err);
            if (rep) d.message_unref(rep);
            goto portal_fail;
        }
        oavx_dbus_iter_t rit;
        if (d.message_iter_init(rep, &rit) && d.message_iter_get_arg_type(&rit) == OAVX_DBUS_TYPE_OBJECT_PATH) {
            const char *rp = NULL;
            d.message_iter_get_basic(&rit, &rp);
            if (rp) snprintf(req_path, sizeof(req_path), "%s", rp);
        }
        d.message_unref(rep);

        uint32_t code = 1;
        if (!portal_wait_response(&d, conn, req_path, &code, NULL, 0, NULL) || code != 0) {
            goto portal_fail;
        }
    }

    /* 3. Start (prompts user to pick monitor/window) */
    {
        char htok[64], req_path[320];
        snprintf(htok, sizeof(htok), "oavx_st_%u", pid_val);
        snprintf(req_path, sizeof(req_path), "/org/freedesktop/portal/desktop/request/%s/%s", sender_tok, htok);

        void *msg = d.message_new_method_call("org.freedesktop.portal.Desktop", "/org/freedesktop/portal/desktop",
                                              "org.freedesktop.portal.ScreenCast", "Start");
        if (!msg) goto portal_fail;
        oavx_dbus_iter_t it, dict;
        d.message_iter_init_append(msg, &it);
        const char *sh_p = session_handle, *parent_win = "", *ht_p = htok;
        d.message_iter_append_basic(&it, OAVX_DBUS_TYPE_OBJECT_PATH, &sh_p);
        d.message_iter_append_basic(&it, OAVX_DBUS_TYPE_STRING, &parent_win);
        d.message_iter_open_container(&it, OAVX_DBUS_TYPE_ARRAY, "{sv}", &dict);
        dbus_dict_add_sv(&d, &dict, "handle_token", OAVX_DBUS_TYPE_STRING, "s", &ht_p);
        d.message_iter_close_container(&it, &dict);

        void *rep = d.connection_send_with_reply_and_block(conn, msg, 10000, &err);
        d.message_unref(msg);
        if (!rep || d.error_is_set(&err)) {
            if (d.error_is_set(&err)) d.error_free(&err);
            if (rep) d.message_unref(rep);
            goto portal_fail;
        }
        oavx_dbus_iter_t rit;
        if (d.message_iter_init(rep, &rit) && d.message_iter_get_arg_type(&rit) == OAVX_DBUS_TYPE_OBJECT_PATH) {
            const char *rp = NULL;
            d.message_iter_get_basic(&rit, &rp);
            if (rp) snprintf(req_path, sizeof(req_path), "%s", rp);
        }
        d.message_unref(rep);

        uint32_t code = 1;
        if (!portal_wait_response(&d, conn, req_path, &code, NULL, 0, &node_id) || code != 0 || node_id == 0) {
            oavx_log_write(OAVX_LOG_ERROR, "capture", "Wayland ScreenCast permission cancelled or no stream selected");
            d.connection_unref(conn);
            avx_dlclose(pw.lib);
            avx_dlclose(d.lib);
            return 1;
        }
    }

    /* 4. OpenPipeWireRemote */
    {
        void *msg = d.message_new_method_call("org.freedesktop.portal.Desktop", "/org/freedesktop/portal/desktop",
                                              "org.freedesktop.portal.ScreenCast", "OpenPipeWireRemote");
        if (!msg) goto portal_fail;
        oavx_dbus_iter_t it, dict;
        d.message_iter_init_append(msg, &it);
        const char *sh_p = session_handle;
        d.message_iter_append_basic(&it, OAVX_DBUS_TYPE_OBJECT_PATH, &sh_p);
        d.message_iter_open_container(&it, OAVX_DBUS_TYPE_ARRAY, "{sv}", &dict);
        d.message_iter_close_container(&it, &dict);

        void *rep = d.connection_send_with_reply_and_block(conn, msg, 10000, &err);
        d.message_unref(msg);
        if (!rep || d.error_is_set(&err)) {
            if (d.error_is_set(&err)) d.error_free(&err);
            if (rep) d.message_unref(rep);
            goto portal_fail;
        }
        oavx_dbus_iter_t rit;
        if (d.message_iter_init(rep, &rit) && d.message_iter_get_arg_type(&rit) == OAVX_DBUS_TYPE_UNIX_FD) {
            d.message_iter_get_basic(&rit, &pw_fd);
        }
        d.message_unref(rep);
    }

    if (pw_fd < 0) goto portal_fail;

    oavx_context_t *ctx = oavx_context_create();
    if (!ctx) {
        close(pw_fd);
        d.connection_unref(conn);
        avx_dlclose(pw.lib);
        avx_dlclose(d.lib);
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
        oavx_context_destroy(ctx);
        close(pw_fd);
        d.connection_unref(conn);
        avx_dlclose(pw.lib);
        avx_dlclose(d.lib);
        return 1;
    }

    if (cfg->mode == OAVX_CAP_MODE_LAN) {
        oavx_stream_set_video_quality(stream, 90);
        oavx_stream_set_audio_compression(stream, OAVX_AUDIO_COMPRESSION_OFF, 0);
    } else {
        oavx_stream_set_audio_compression(stream, OAVX_AUDIO_COMPRESSION_ADAPTIVE, 128);
    }

    pw.pw_init(NULL, NULL);
    struct pw_thread_loop *pw_loop = pw.pw_thread_loop_new("openavx-cap-pw", NULL);
    struct pw_context *pw_ctx = pw_loop ? pw.pw_context_new(pw.pw_thread_loop_get_loop(pw_loop), NULL, 0) : NULL;
    struct pw_core *pw_core = pw_ctx ? pw.pw_context_connect_fd(pw_ctx, pw_fd, NULL, 0) : NULL;
    if (!pw_core) {
        if (pw_ctx) pw.pw_context_destroy(pw_ctx);
        if (pw_loop) pw.pw_thread_loop_destroy(pw_loop);
        pw.pw_deinit();
        oavx_stream_close(stream);
        oavx_context_destroy(ctx);
        close(pw_fd);
        d.connection_unref(conn);
        avx_dlclose(pw.lib);
        avx_dlclose(d.lib);
        return 1;
    }

    struct pw_properties *props = pw.pw_properties_new(
        PW_KEY_MEDIA_TYPE, "Video",
        PW_KEY_MEDIA_CATEGORY, "Capture",
        PW_KEY_MEDIA_ROLE, "Screen",
        NULL);
    struct pw_stream *pw_st = pw.pw_stream_new(pw_core, "openavx-capture", props);
    if (!pw_st) {
        pw.pw_core_disconnect(pw_core);
        pw.pw_context_destroy(pw_ctx);
        pw.pw_thread_loop_destroy(pw_loop);
        pw.pw_deinit();
        oavx_stream_close(stream);
        oavx_context_destroy(ctx);
        d.connection_unref(conn);
        avx_dlclose(pw.lib);
        avx_dlclose(d.lib);
        return 1;
    }

    wayland_pw_state_t st;
    memset(&st, 0, sizeof(st));
    st.pw = &pw;
    st.cfg = cfg;
    st.stream = stream;
    st.pw_stream = pw_st;

    static const struct pw_stream_events pw_events = {
        PW_VERSION_STREAM_EVENTS,
        .param_changed = on_pw_cap_param_changed,
        .process = on_pw_cap_process,
    };
    pw.pw_stream_add_listener(pw_st, &st.listener, &pw_events, &st);

    uint8_t pod_buf[1024];
    struct spa_pod_builder b = SPA_POD_BUILDER_INIT(pod_buf, sizeof(pod_buf));
    const struct spa_pod *params[1];
    params[0] = spa_pod_builder_add_object(
        &b, SPA_TYPE_OBJECT_Format, SPA_PARAM_EnumFormat,
        SPA_FORMAT_mediaType, SPA_POD_Id(SPA_MEDIA_TYPE_video),
        SPA_FORMAT_mediaSubtype, SPA_POD_Id(SPA_MEDIA_SUBTYPE_raw),
        SPA_FORMAT_VIDEO_format, SPA_POD_CHOICE_ENUM_Id(7,
            SPA_VIDEO_FORMAT_BGRx,
            SPA_VIDEO_FORMAT_BGRx,
            SPA_VIDEO_FORMAT_BGRA,
            SPA_VIDEO_FORMAT_RGBx,
            SPA_VIDEO_FORMAT_RGBA,
            SPA_VIDEO_FORMAT_NV12,
            SPA_VIDEO_FORMAT_P010_10LE),
        SPA_FORMAT_VIDEO_size, SPA_POD_CHOICE_RANGE_Rectangle(
            &SPA_RECTANGLE(1920, 1080), &SPA_RECTANGLE(1, 1), &SPA_RECTANGLE(8192, 8192)),
        SPA_FORMAT_VIDEO_framerate, SPA_POD_CHOICE_RANGE_Fraction(
            &SPA_FRACTION(cfg->fps, 1), &SPA_FRACTION(0, 1), &SPA_FRACTION(240, 1)));

    if (pw.pw_stream_connect(pw_st, PW_DIRECTION_INPUT, node_id,
                             PW_STREAM_FLAG_AUTOCONNECT | PW_STREAM_FLAG_MAP_BUFFERS, params, 1) < 0) {
        pw.pw_stream_destroy(pw_st);
        pw.pw_core_disconnect(pw_core);
        pw.pw_context_destroy(pw_ctx);
        pw.pw_thread_loop_destroy(pw_loop);
        pw.pw_deinit();
        oavx_stream_close(stream);
        oavx_context_destroy(ctx);
        d.connection_unref(conn);
        avx_dlclose(pw.lib);
        avx_dlclose(d.lib);
        return 1;
    }

    openavx_cli_header("capture");
    openavx_cli_kv("Stream", "%s", cfg->stream_name);
    openavx_cli_kv("Mode", "%s", cfg->mode == OAVX_CAP_MODE_CLOUD ? "Cloud (H.264 + RUDP)" : "LAN (SpeedHQ + TCP)");
    openavx_cli_kv("Audio", "%s", cfg->audio_enabled ? "System Monitor (48kHz stereo)" : "Disabled");
    openavx_cli_kv("E2EE", "%s", cfg->passphrase[0] ? "Enabled" : "Disabled");

    linux_audio_ctx_t actx;
    memset(&actx, 0, sizeof(actx));
    if (cfg->audio_enabled) {
        linux_audio_start(&actx, stream);
    }

    pw.pw_thread_loop_start(pw_loop);
    while (g_cap_running) {
        cap_sleep_us(50000);
    }
    pw.pw_thread_loop_stop(pw_loop);

    if (cfg->audio_enabled) {
        linux_audio_stop(&actx);
    }
    free(st.uyvy_buf);
    free(st.p216_buf);
    pw.pw_stream_destroy(pw_st);
    pw.pw_core_disconnect(pw_core);
    pw.pw_context_destroy(pw_ctx);
    pw.pw_thread_loop_destroy(pw_loop);
    pw.pw_deinit();
    oavx_stream_close(stream);
    oavx_context_destroy(ctx);
    d.connection_unref(conn);
    avx_dlclose(pw.lib);
    avx_dlclose(d.lib);
    return 0;

portal_fail:
    if (pw_fd >= 0) close(pw_fd);
    d.connection_unref(conn);
    avx_dlclose(pw.lib);
    avx_dlclose(d.lib);
    return -1;
}

static int run_linux_capture(const openavx_capture_cfg_t *cfg) {
    const char *xdg_sess = getenv("XDG_SESSION_TYPE");
    const char *wl_disp = getenv("WAYLAND_DISPLAY");
    if ((wl_disp && wl_disp[0]) || (xdg_sess && strcmp(xdg_sess, "wayland") == 0)) {
        int wl_rc = run_linux_wayland_capture(cfg);
        if (wl_rc >= 0) {
            return wl_rc;
        }
        oavx_log_write(OAVX_LOG_WARN, "capture",
                       "Wayland PipeWire/Portal capture unavailable, falling back to X11 XShm");
    }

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
        /* X11 XShmGetImage captures 8-bit SDR desktop: 0 = SDR / BT.709 default */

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

#if defined(_WIN32)

static const GUID OAVX_CLSID_MMDeviceEnumerator = {
    0xbcde0395, 0xe52f, 0x467c, {0x8e, 0x3d, 0xc4, 0x57, 0x92, 0x91, 0x69, 0x2e}};
static const GUID OAVX_IID_IMMDeviceEnumerator = {
    0xa95664d2, 0x9614, 0x4f35, {0xa7, 0x46, 0xde, 0x8d, 0xb6, 0x36, 0x17, 0xe6}};
static const GUID OAVX_IID_IAudioClient = {
    0x1cb9ad4c, 0xdbfa, 0x4c32, {0xb1, 0x78, 0xc2, 0xf5, 0x68, 0xa7, 0x03, 0xb2}};
static const GUID OAVX_IID_IAudioCaptureClient = {
    0xc8adbd64, 0xe71e, 0x48a0, {0xa4, 0xde, 0x18, 0x5c, 0x39, 0x5c, 0xd3, 0x17}};
static const GUID OAVX_IID_IDXGIDevice = {0x54ec77fa, 0x1377, 0x44e6, {0x8c, 0x32, 0x88, 0xfd, 0x5f, 0x44, 0xc8, 0x4c}};
static const GUID OAVX_IID_IDXGIAdapter = {
    0x2411e7e1, 0x12ac, 0x4ccf, {0xbd, 0x14, 0x97, 0x98, 0xe8, 0x53, 0x4d, 0xc0}};
static const GUID OAVX_IID_IDXGIOutput1 = {
    0x00cddea8, 0x939b, 0x4b83, {0xa3, 0x40, 0xa6, 0x85, 0x22, 0x66, 0x66, 0xcc}};
static const GUID OAVX_IID_IDXGIOutput6 = {
    0x068346e8, 0xaaec, 0x4b84, {0xad, 0xd7, 0x13, 0x7f, 0x51, 0x3f, 0x77, 0xa1}};
static const GUID OAVX_IID_IDXGIOutput5 = {
    0x80a07424, 0xab52, 0x42eb, {0x83, 0x3c, 0x0c, 0x42, 0xfd, 0x28, 0x2d, 0x98}};
static const GUID OAVX_IID_ID3D11VideoContext1 = {
    0xa7f026da, 0xa5f8, 0x4487, {0xa5, 0x64, 0x15, 0xe3, 0x43, 0x57, 0x65, 0x1e}};

static HRESULT win32_duplicate_output(IDXGIOutput1 *output1, IDXGIOutput5 *output5, ID3D11Device *dev, bool use_hdr,
                                      IDXGIOutputDuplication **out_dupl) {
    if (use_hdr && output5) {
        static const DXGI_FORMAT hdr_fmts[3] = {
            DXGI_FORMAT_R16G16B16A16_FLOAT,
            DXGI_FORMAT_R10G10B10A2_UNORM,
            DXGI_FORMAT_B8G8R8A8_UNORM,
        };
        HRESULT hr = IDXGIOutput5_DuplicateOutput1(output5, (IUnknown *)dev, 0, 3, hdr_fmts, out_dupl);
        if (SUCCEEDED(hr) && *out_dupl) return hr;
    }
    return IDXGIOutput1_DuplicateOutput(output1, (IUnknown *)dev, out_dupl);
}

static void win32_configure_vp_hdr(ID3D11VideoContext *vctx, ID3D11VideoProcessor *vp, DXGI_FORMAT in_fmt,
                                   uint8_t out_transfer) {
    if (!vctx || !vp) return;
    ID3D11VideoContext1 *vctx1 = NULL;
    if (FAILED(ID3D11VideoContext_QueryInterface(vctx, &OAVX_IID_ID3D11VideoContext1, (void **)&vctx1)) || !vctx1) {
        return;
    }
    DXGI_COLOR_SPACE_TYPE in_cs = DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709;
    if (in_fmt == DXGI_FORMAT_R16G16B16A16_FLOAT) {
        in_cs = DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709;
    } else if (in_fmt == DXGI_FORMAT_R10G10B10A2_UNORM) {
        in_cs = DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020;
    }
    DXGI_COLOR_SPACE_TYPE out_cs = (out_transfer == OAVX_COLOR_TRANSFER_BT2100_HLG)
                                       ? DXGI_COLOR_SPACE_YCBCR_STUDIO_GHLG_TOPLEFT_P2020
                                       : DXGI_COLOR_SPACE_YCBCR_STUDIO_G2084_LEFT_P2020;
    ID3D11VideoContext1_VideoProcessorSetStreamColorSpace1(vctx1, vp, 0, in_cs);
    ID3D11VideoContext1_VideoProcessorSetOutputColorSpace1(vctx1, vp, out_cs);
    ID3D11VideoContext1_Release(vctx1);
}

static void win32_query_dxgi_colorimetry(IDXGIOutput *output, uint8_t *out_tr, uint8_t *out_mx, uint8_t *out_pr) {
    *out_tr = OAVX_COLOR_TRANSFER_SDR;
    *out_mx = OAVX_COLOR_MATRIX_BT709;
    *out_pr = OAVX_COLOR_PRIMARIES_BT709;
    if (!output) return;
    IDXGIOutput6 *output6 = NULL;
    if (SUCCEEDED(IDXGIOutput_QueryInterface(output, &OAVX_IID_IDXGIOutput6, (void **)&output6)) && output6) {
        DXGI_OUTPUT_DESC1 desc1;
        memset(&desc1, 0, sizeof(desc1));
        if (SUCCEEDED(IDXGIOutput6_GetDesc1(output6, &desc1))) {
            oavx_capture_color_from_dxgi((uint32_t)desc1.ColorSpace, out_tr, out_mx, out_pr);
        }
        IDXGIOutput6_Release(output6);
    }
}
static const GUID OAVX_IID_ID3D11Texture2D = {
    0x6f15aaf2, 0xd208, 0x4e89, {0x9a, 0xb4, 0x48, 0x95, 0x35, 0xd3, 0x4f, 0x9c}};
static const GUID OAVX_IID_ID3D11VideoDevice = {
    0x10ec4d5b, 0x975a, 0x4689, {0xb9, 0xe4, 0xd0, 0xaa, 0xc3, 0x0f, 0xe3, 0x33}};
static const GUID OAVX_IID_ID3D11VideoContext = {
    0x61f21c45, 0x3c0e, 0x4a74, {0x9c, 0xea, 0x67, 0x10, 0x0d, 0x9a, 0xd5, 0xe4}};

typedef HRESULT(WINAPI *fn_D3D11CreateDevice)(IDXGIAdapter *, D3D_DRIVER_TYPE, HMODULE, UINT, const D3D_FEATURE_LEVEL *,
                                              UINT, UINT, ID3D11Device **, D3D_FEATURE_LEVEL *, ID3D11DeviceContext **);

typedef struct win32_audio_ctx {
    oavx_stream_t *stream;
    HANDLE thread;
} win32_audio_ctx_t;

static bool win32_default_render_id_changed(IMMDeviceEnumerator *enumerator, const wchar_t *cur_id) {
    if (!enumerator || !cur_id) return false;
    IMMDevice *def_dev = NULL;
    if (FAILED(IMMDeviceEnumerator_GetDefaultAudioEndpoint(enumerator, eRender, eConsole, &def_dev)) || !def_dev) {
        return false;
    }
    LPWSTR def_id = NULL;
    bool changed = false;
    if (SUCCEEDED(IMMDevice_GetId(def_dev, &def_id)) && def_id) {
        changed = (wcscmp(cur_id, def_id) != 0);
        CoTaskMemFree(def_id);
    }
    IMMDevice_Release(def_dev);
    return changed;
}

static bool win32_wasapi_open(IMMDeviceEnumerator *enumerator, IMMDevice **out_dev, LPWSTR *out_id,
                              IAudioClient **out_client, IAudioCaptureClient **out_cap, WAVEFORMATEX **out_pwfx) {
    IMMDevice *device = NULL;
    LPWSTR dev_id = NULL;
    IAudioClient *client = NULL;
    IAudioCaptureClient *cap = NULL;
    WAVEFORMATEX *pwfx = NULL;

    if (FAILED(IMMDeviceEnumerator_GetDefaultAudioEndpoint(enumerator, eRender, eConsole, &device)) || !device) {
        goto fail;
    }
    IMMDevice_GetId(device, &dev_id);
    if (FAILED(IMMDevice_Activate(device, &OAVX_IID_IAudioClient, CLSCTX_ALL, NULL, (void **)&client)) || !client) {
        goto fail;
    }
    if (FAILED(IAudioClient_GetMixFormat(client, &pwfx)) || !pwfx) {
        goto fail;
    }
    if (FAILED(IAudioClient_Initialize(client, AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_LOOPBACK, 200000, 0, pwfx,
                                       NULL))) {
        goto fail;
    }
    if (FAILED(IAudioClient_GetService(client, &OAVX_IID_IAudioCaptureClient, (void **)&cap)) || !cap) {
        goto fail;
    }
    if (FAILED(IAudioClient_Start(client))) {
        goto fail;
    }

    *out_dev = device;
    *out_id = dev_id;
    *out_client = client;
    *out_cap = cap;
    *out_pwfx = pwfx;
    return true;

fail:
    if (pwfx) CoTaskMemFree(pwfx);
    if (cap) IAudioCaptureClient_Release(cap);
    if (client) IAudioClient_Release(client);
    if (dev_id) CoTaskMemFree(dev_id);
    if (device) IMMDevice_Release(device);
    return false;
}

static DWORD WINAPI win32_wasapi_audio_thread(LPVOID arg) {
    win32_audio_ctx_t *actx = (win32_audio_ctx_t *)arg;
    CoInitializeEx(NULL, COINIT_MULTITHREADED);

    IMMDeviceEnumerator *enumerator = NULL;
    if (FAILED(CoCreateInstance(&OAVX_CLSID_MMDeviceEnumerator, NULL, CLSCTX_ALL, &OAVX_IID_IMMDeviceEnumerator,
                                (void **)&enumerator)) ||
        !enumerator) {
        CoUninitialize();
        return 0;
    }

    float left[4096];
    float right[4096];
    uint64_t start_ns = cap_now_ns();
    uint64_t pts_ns = 0;
    bool ever_opened = false;
    bool open_warned = false;

    while (g_cap_running) {
        IMMDevice *device = NULL;
        LPWSTR dev_id = NULL;
        IAudioClient *client = NULL;
        IAudioCaptureClient *cap = NULL;
        WAVEFORMATEX *pwfx = NULL;

        if (!win32_wasapi_open(enumerator, &device, &dev_id, &client, &cap, &pwfx)) {
            if (!open_warned) {
                oavx_log_write(OAVX_LOG_WARN, "capture",
                               "WASAPI loopback unavailable, waiting for audio device...");
                open_warned = true;
            }
            for (int w = 0; w < 5 && g_cap_running; ++w) Sleep(100);
            continue;
        }

        if (ever_opened) {
            oavx_log_write(OAVX_LOG_INFO, "capture", "WASAPI loopback audio recovered");
            uint64_t elapsed = cap_now_ns() - start_ns;
            if (elapsed > pts_ns) pts_ns = elapsed;
        }
        ever_opened = true;
        open_warned = false;

        uint32_t sample_rate = pwfx->nSamplesPerSec ? pwfx->nSamplesPerSec : 48000;
        uint16_t src_ch = pwfx->nChannels ? pwfx->nChannels : 2;
        bool is_float = (pwfx->wFormatTag == WAVE_FORMAT_IEEE_FLOAT) ||
                        (pwfx->wFormatTag == WAVE_FORMAT_EXTENSIBLE && pwfx->wBitsPerSample == 32);
        int idle_ticks = 0;

        while (g_cap_running) {
            UINT32 pkt_frames = 0;
            HRESULT hr = IAudioCaptureClient_GetNextPacketSize(cap, &pkt_frames);
            if (FAILED(hr)) {
                oavx_log_write(OAVX_LOG_WARN, "capture",
                               "WASAPI loopback stream interrupted (hr=0x%08lx), recovering...",
                               (unsigned long)hr);
                break;
            }
            if (pkt_frames == 0) {
                Sleep(5);
                if (++idle_ticks >= 200) {
                    idle_ticks = 0;
                    if (win32_default_render_id_changed(enumerator, dev_id)) {
                        oavx_log_write(OAVX_LOG_INFO, "capture",
                                       "WASAPI default audio device changed, switching loopback endpoint");
                        break;
                    }
                }
                continue;
            }
            idle_ticks = 0;

            BYTE *data = NULL;
            UINT32 num_frames = 0;
            DWORD flags = 0;
            hr = IAudioCaptureClient_GetBuffer(cap, &data, &num_frames, &flags, NULL, NULL);
            if (FAILED(hr)) {
                oavx_log_write(OAVX_LOG_WARN, "capture",
                               "WASAPI GetBuffer failed (hr=0x%08lx), recovering...",
                               (unsigned long)hr);
                break;
            }

            UINT32 off = 0;
            while (off < num_frames) {
                UINT32 chunk = num_frames - off;
                if (chunk > 4096) chunk = 4096;
                if ((flags & AUDCLNT_BUFFERFLAGS_SILENT) || !data) {
                    memset(left, 0, chunk * sizeof(float));
                    memset(right, 0, chunk * sizeof(float));
                } else if (is_float) {
                    const float *f = (const float *)data + (size_t)off * src_ch;
                    for (UINT32 i = 0; i < chunk; ++i) {
                        left[i] = f[i * src_ch];
                        right[i] = (src_ch > 1) ? f[i * src_ch + 1] : left[i];
                    }
                } else {
                    const int16_t *s = (const int16_t *)data + (size_t)off * src_ch;
                    for (UINT32 i = 0; i < chunk; ++i) {
                        left[i] = (float)s[i * src_ch] / 32768.0f;
                        right[i] = (src_ch > 1) ? ((float)s[i * src_ch + 1] / 32768.0f) : left[i];
                    }
                }

                oavx_audio_frame_t af;
                memset(&af, 0, sizeof(af));
                af.sample_rate = sample_rate;
                af.channels = 2;
                af.frames = chunk;
                af.format = OAVX_AUDIO_FMT_FLT_PLANAR;
                af.planes[0] = left;
                af.planes[1] = right;
                af.stride_bytes = chunk * sizeof(float);
                af.pts_ns = (int64_t)pts_ns;
                oavx_stream_send_audio(actx->stream, &af);

                pts_ns += ((uint64_t)chunk * 1000000000ULL) / sample_rate;
                off += chunk;
            }
            hr = IAudioCaptureClient_ReleaseBuffer(cap, num_frames);
            if (FAILED(hr)) {
                oavx_log_write(OAVX_LOG_WARN, "capture",
                               "WASAPI ReleaseBuffer failed (hr=0x%08lx), recovering...",
                               (unsigned long)hr);
                break;
            }
        }

        IAudioClient_Stop(client);
        CoTaskMemFree(pwfx);
        IAudioCaptureClient_Release(cap);
        IAudioClient_Release(client);
        if (dev_id) CoTaskMemFree(dev_id);
        IMMDevice_Release(device);

        if (g_cap_running) {
            for (int w = 0; w < 3 && g_cap_running; ++w) Sleep(100);
        }
    }

    IMMDeviceEnumerator_Release(enumerator);
    CoUninitialize();
    return 0;
}

static int run_win32_capture(const openavx_capture_cfg_t *cfg) {
    HMODULE d3d11_dll = LoadLibraryA("d3d11.dll");
    if (!d3d11_dll) {
        oavx_log_write(OAVX_LOG_ERROR, "capture", "Failed to load d3d11.dll");
        return 1;
    }
    fn_D3D11CreateDevice p_D3D11CreateDevice =
        (fn_D3D11CreateDevice)(void *)GetProcAddress(d3d11_dll, "D3D11CreateDevice");
    if (!p_D3D11CreateDevice) {
        FreeLibrary(d3d11_dll);
        return 1;
    }

    ID3D11Device *dev = NULL;
    ID3D11DeviceContext *ctx = NULL;
    D3D_FEATURE_LEVEL fl;
    if (FAILED(p_D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, D3D11_CREATE_DEVICE_BGRA_SUPPORT, NULL, 0,
                                   D3D11_SDK_VERSION, &dev, &fl, &ctx)) ||
        !dev || !ctx) {
        oavx_log_write(OAVX_LOG_ERROR, "capture", "D3D11CreateDevice failed");
        FreeLibrary(d3d11_dll);
        return 1;
    }

    IDXGIDevice *dxgi_dev = NULL;
    IDXGIAdapter *adapter = NULL;
    IDXGIOutput *output = NULL;
    IDXGIOutput1 *output1 = NULL;
    IDXGIOutput5 *output5 = NULL;
    IDXGIOutputDuplication *dupl = NULL;
    uint8_t win_color_transfer = OAVX_COLOR_TRANSFER_SDR;
    uint8_t win_color_matrix = OAVX_COLOR_MATRIX_BT709;
    uint8_t win_color_primaries = OAVX_COLOR_PRIMARIES_BT709;
    if (FAILED(ID3D11Device_QueryInterface(dev, &OAVX_IID_IDXGIDevice, (void **)&dxgi_dev)) ||
        FAILED(IDXGIDevice_GetParent(dxgi_dev, &OAVX_IID_IDXGIAdapter, (void **)&adapter)) ||
        FAILED(IDXGIAdapter_EnumOutputs(adapter, (UINT)cfg->display_index, &output)) ||
        FAILED(IDXGIOutput_QueryInterface(output, &OAVX_IID_IDXGIOutput1, (void **)&output1))) {
        oavx_log_write(OAVX_LOG_ERROR, "capture", "DXGI DuplicateOutput failed for display %d", cfg->display_index);
        if (output1) IDXGIOutput1_Release(output1);
        if (output) IDXGIOutput_Release(output);
        if (adapter) IDXGIAdapter_Release(adapter);
        if (dxgi_dev) IDXGIDevice_Release(dxgi_dev);
        ID3D11DeviceContext_Release(ctx);
        ID3D11Device_Release(dev);
        FreeLibrary(d3d11_dll);
        return 1;
    }
    win32_query_dxgi_colorimetry(output, &win_color_transfer, &win_color_matrix, &win_color_primaries);
    bool win_hdr = (win_color_transfer == OAVX_COLOR_TRANSFER_BT2100_PQ ||
                    win_color_transfer == OAVX_COLOR_TRANSFER_BT2100_HLG);
    IDXGIOutput_QueryInterface(output, &OAVX_IID_IDXGIOutput5, (void **)&output5);
    if (FAILED(win32_duplicate_output(output1, output5, dev, win_hdr, &dupl))) {
        oavx_log_write(OAVX_LOG_ERROR, "capture", "DXGI DuplicateOutput failed for display %d", cfg->display_index);
        if (dupl) IDXGIOutputDuplication_Release(dupl);
        if (output5) IDXGIOutput5_Release(output5);
        if (output1) IDXGIOutput1_Release(output1);
        if (output) IDXGIOutput_Release(output);
        if (adapter) IDXGIAdapter_Release(adapter);
        if (dxgi_dev) IDXGIDevice_Release(dxgi_dev);
        ID3D11DeviceContext_Release(ctx);
        ID3D11Device_Release(dev);
        FreeLibrary(d3d11_dll);
        return 1;
    }

    DXGI_OUTDUPL_DESC ddesc;
    IDXGIOutputDuplication_GetDesc(dupl, &ddesc);
    uint32_t width = ddesc.ModeDesc.Width;
    uint32_t height = ddesc.ModeDesc.Height;

    /* Set up GPU BGRA/HDR -> P010 (HDR) or NV12 (SDR) VideoProcessor when available */
    ID3D11VideoDevice *vdev = NULL;
    ID3D11VideoContext *vctx = NULL;
    ID3D11VideoProcessorEnumerator *vp_enum = NULL;
    ID3D11VideoProcessor *vp = NULL;
    ID3D11Texture2D *nv12_gpu = NULL;
    ID3D11Texture2D *staging_tex = NULL;
    ID3D11VideoProcessorOutputView *vp_out = NULL;
    bool use_nv12_gpu = false;
    bool use_p010_gpu = false;
    uint8_t *win_p216_buf = NULL;
    size_t win_p216_size = 0;

    if (SUCCEEDED(ID3D11Device_QueryInterface(dev, &OAVX_IID_ID3D11VideoDevice, (void **)&vdev)) &&
        SUCCEEDED(ID3D11DeviceContext_QueryInterface(ctx, &OAVX_IID_ID3D11VideoContext, (void **)&vctx))) {
        D3D11_VIDEO_PROCESSOR_CONTENT_DESC cdesc;
        memset(&cdesc, 0, sizeof(cdesc));
        cdesc.InputFrameFormat = D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE;
        cdesc.InputWidth = width;
        cdesc.InputHeight = height;
        cdesc.OutputWidth = width;
        cdesc.OutputHeight = height;
        cdesc.Usage = D3D11_VIDEO_USAGE_OPTIMAL_SPEED;
        if (SUCCEEDED(ID3D11VideoDevice_CreateVideoProcessorEnumerator(vdev, &cdesc, &vp_enum)) &&
            SUCCEEDED(ID3D11VideoDevice_CreateVideoProcessor(vdev, vp_enum, 0, &vp))) {
            DXGI_FORMAT vp_fmt = win_hdr ? DXGI_FORMAT_P010 : DXGI_FORMAT_NV12;
            D3D11_TEXTURE2D_DESC td;
            memset(&td, 0, sizeof(td));
            td.Width = width;
            td.Height = height;
            td.MipLevels = 1;
            td.ArraySize = 1;
            td.Format = vp_fmt;
            td.SampleDesc.Count = 1;
            td.Usage = D3D11_USAGE_DEFAULT;
            td.BindFlags = D3D11_BIND_RENDER_TARGET;
            if (FAILED(ID3D11Device_CreateTexture2D(dev, &td, NULL, &nv12_gpu)) && win_hdr) {
                vp_fmt = DXGI_FORMAT_NV12;
                td.Format = vp_fmt;
                ID3D11Device_CreateTexture2D(dev, &td, NULL, &nv12_gpu);
            }
            if (nv12_gpu) {
                D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC ovd;
                memset(&ovd, 0, sizeof(ovd));
                ovd.ViewDimension = D3D11_VPOV_DIMENSION_TEXTURE2D;
                if (SUCCEEDED(ID3D11VideoDevice_CreateVideoProcessorOutputView(vdev, (ID3D11Resource *)nv12_gpu,
                                                                               vp_enum, &ovd, &vp_out))) {
                    td.Usage = D3D11_USAGE_STAGING;
                    td.BindFlags = 0;
                    td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
                    if (SUCCEEDED(ID3D11Device_CreateTexture2D(dev, &td, NULL, &staging_tex))) {
                        use_nv12_gpu = (vp_fmt == DXGI_FORMAT_NV12);
                        use_p010_gpu = (vp_fmt == DXGI_FORMAT_P010);
                        if (use_p010_gpu) {
                            win_p216_size = (size_t)width * (size_t)height * 4U;
                            win_p216_buf = (uint8_t *)malloc(win_p216_size);
                            if (!win_p216_buf) use_p010_gpu = false;
                        }
                    }
                }
            }
        }
    }

    if (!use_nv12_gpu && !use_p010_gpu) {
        if (staging_tex) {
            ID3D11Texture2D_Release(staging_tex);
            staging_tex = NULL;
        }
        D3D11_TEXTURE2D_DESC td;
        memset(&td, 0, sizeof(td));
        td.Width = width;
        td.Height = height;
        td.MipLevels = 1;
        td.ArraySize = 1;
        td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_STAGING;
        td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ID3D11Device_CreateTexture2D(dev, &td, NULL, &staging_tex);
    }

    oavx_context_t *octx = oavx_context_create();
    oavx_stream_config_t scfg;
    oavx_stream_config_init(&scfg);
    scfg.name = cfg->stream_name;
    scfg.direction = OAVX_DIR_TRANSMIT;
    scfg.clock_sync = true;
    scfg.passphrase = cfg->passphrase[0] ? cfg->passphrase : NULL;
    if (use_p010_gpu) {
        scfg.transport = (cfg->mode == OAVX_CAP_MODE_CLOUD) ? OAVX_TRANSPORT_RUDP : OAVX_TRANSPORT_TCP;
        scfg.video_codec_fourcc = OAVX_FOURCC_VIDEO_TYPE_HEVC;
        scfg.video_bitrate_kbps = (cfg->mode == OAVX_CAP_MODE_CLOUD) ? 6000 : 25000;
        scfg.keyframe_interval = (uint32_t)(cfg->fps * (cfg->mode == OAVX_CAP_MODE_CLOUD ? 2 : 1));
    } else if (cfg->mode == OAVX_CAP_MODE_CLOUD) {
        scfg.transport = OAVX_TRANSPORT_RUDP;
        scfg.video_codec_fourcc = OAVX_FOURCC_VIDEO_TYPE_H264;
        scfg.video_bitrate_kbps = 6000;
        scfg.keyframe_interval = (uint32_t)(cfg->fps * 2);
    } else {
        scfg.transport = OAVX_TRANSPORT_TCP;
        scfg.video_codec_fourcc = OAVX_FOURCC_VIDEO_TYPE_SHQ2;
    }

    oavx_stream_t *stream = octx ? oavx_stream_open(octx, &scfg) : NULL;
    if (!stream) {
        oavx_log_write(OAVX_LOG_ERROR, "capture", "oavx_stream_open failed for '%s'", cfg->stream_name);
        if (octx) oavx_context_destroy(octx);
        goto cleanup;
    }

    if (cfg->mode == OAVX_CAP_MODE_LAN) {
        oavx_stream_set_video_quality(stream, 90);
        oavx_stream_set_audio_compression(stream, OAVX_AUDIO_COMPRESSION_OFF, 0);
    } else {
        oavx_stream_set_audio_compression(stream, OAVX_AUDIO_COMPRESSION_ADAPTIVE, 128);
    }

    openavx_cli_header("capture");
    openavx_cli_kv("Stream", "%s", cfg->stream_name);
    openavx_cli_kv("Display", "Monitor %d (%ux%u @ %dfps, %s)", cfg->display_index, (unsigned)width, (unsigned)height,
                   cfg->fps, use_p010_gpu ? "GPU P010->P216" : (use_nv12_gpu ? "GPU NV12" : "BGRA"));
    openavx_cli_kv("Mode", "%s",
                   use_p010_gpu
                       ? (cfg->mode == OAVX_CAP_MODE_CLOUD ? "Cloud (10-bit HEVC + RUDP)" : "LAN (10-bit HEVC + TCP)")
                       : (cfg->mode == OAVX_CAP_MODE_CLOUD ? "Cloud (H.264 + RUDP)" : "LAN (SpeedHQ + TCP)"));
    openavx_cli_kv("Audio", "%s", cfg->audio_enabled ? "WASAPI Loopback" : "Disabled");

    win32_audio_ctx_t actx;
    memset(&actx, 0, sizeof(actx));
    actx.stream = stream;
    if (cfg->audio_enabled) {
        actx.thread = CreateThread(NULL, 0, win32_wasapi_audio_thread, &actx, 0, NULL);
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

        DXGI_OUTDUPL_FRAME_INFO finfo;
        IDXGIResource *res = NULL;
        HRESULT hr = IDXGIOutputDuplication_AcquireNextFrame(dupl, 16, &finfo, &res);
        if (hr == DXGI_ERROR_WAIT_TIMEOUT) {
            frame_idx++;
            continue;
        }
        if (hr == DXGI_ERROR_ACCESS_LOST) {
            IDXGIOutputDuplication_Release(dupl);
            dupl = NULL;
            Sleep(50);
            win32_query_dxgi_colorimetry(output, &win_color_transfer, &win_color_matrix, &win_color_primaries);
            win_hdr = (win_color_transfer == OAVX_COLOR_TRANSFER_BT2100_PQ ||
                       win_color_transfer == OAVX_COLOR_TRANSFER_BT2100_HLG);
            win32_duplicate_output(output1, output5, dev, win_hdr, &dupl);
            if (!dupl) break;
            continue;
        }
        if (FAILED(hr) || !res) continue;

        ID3D11Texture2D *desktop_tex = NULL;
        if (SUCCEEDED(IDXGIResource_QueryInterface(res, &OAVX_IID_ID3D11Texture2D, (void **)&desktop_tex)) &&
            desktop_tex && staging_tex) {
            if (use_nv12_gpu || use_p010_gpu) {
                if (use_p010_gpu) {
                    D3D11_TEXTURE2D_DESC dtd;
                    ID3D11Texture2D_GetDesc(desktop_tex, &dtd);
                    win32_configure_vp_hdr(vctx, vp, dtd.Format, win_color_transfer);
                }
                D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC ivd;
                memset(&ivd, 0, sizeof(ivd));
                ivd.ViewDimension = D3D11_VPIV_DIMENSION_TEXTURE2D;
                ID3D11VideoProcessorInputView *vp_in = NULL;
                if (SUCCEEDED(ID3D11VideoDevice_CreateVideoProcessorInputView(vdev, (ID3D11Resource *)desktop_tex,
                                                                              vp_enum, &ivd, &vp_in))) {
                    D3D11_VIDEO_PROCESSOR_STREAM st;
                    memset(&st, 0, sizeof(st));
                    st.Enable = TRUE;
                    st.pInputSurface = vp_in;
                    ID3D11VideoContext_VideoProcessorBlt(vctx, vp, vp_out, 0, 1, &st);
                    ID3D11VideoProcessorInputView_Release(vp_in);
                    ID3D11DeviceContext_CopyResource(ctx, (ID3D11Resource *)staging_tex, (ID3D11Resource *)nv12_gpu);
                }
            } else {
                ID3D11DeviceContext_CopyResource(ctx, (ID3D11Resource *)staging_tex, (ID3D11Resource *)desktop_tex);
            }

            D3D11_MAPPED_SUBRESOURCE mapped;
            if (SUCCEEDED(ID3D11DeviceContext_Map(ctx, (ID3D11Resource *)staging_tex, 0, D3D11_MAP_READ, 0, &mapped))) {
                oavx_video_frame_t vf;
                memset(&vf, 0, sizeof(vf));
                vf.width = width;
                vf.height = height;
                vf.scan_type = OAVX_SCAN_PROGRESSIVE;
                vf.framerate.num = (uint32_t)cfg->fps;
                vf.framerate.den = 1;
                vf.pts_ns = (int64_t)(frame_idx * frame_interval_ns);
                vf.color_transfer = win_color_transfer;
                vf.color_matrix = win_color_matrix;
                vf.color_primaries = win_color_primaries;
                if (use_p010_gpu && win_p216_buf) {
                    const uint8_t *src_y = (const uint8_t *)mapped.pData;
                    const uint8_t *src_uv = src_y + (size_t)mapped.RowPitch * height;
                    oavx_capture_p010_to_p216(src_y, mapped.RowPitch, src_uv, mapped.RowPitch, win_p216_buf, width,
                                              height);
                    vf.fourcc = OAVX_FOURCC_VIDEO_TYPE_P216;
                    vf.planes[0] = win_p216_buf;
                    vf.planes[1] = win_p216_buf + (size_t)width * (size_t)height * 2U;
                    vf.strides[0] = (size_t)width * 2U;
                    vf.strides[1] = (size_t)width * 2U;
                } else if (use_nv12_gpu) {
                    vf.fourcc = OAVX_FOURCC_VIDEO_TYPE_NV12;
                    vf.planes[0] = (uint8_t *)mapped.pData;
                    vf.planes[1] = (uint8_t *)mapped.pData + (size_t)mapped.RowPitch * height;
                    vf.strides[0] = mapped.RowPitch;
                    vf.strides[1] = mapped.RowPitch;
                } else {
                    vf.fourcc = OAVX_FOURCC_VIDEO_TYPE_BGRA;
                    vf.planes[0] = (uint8_t *)mapped.pData;
                    vf.strides[0] = mapped.RowPitch;
                }
                oavx_stream_send_video(stream, &vf);
                ID3D11DeviceContext_Unmap(ctx, (ID3D11Resource *)staging_tex, 0);
            }
            ID3D11Texture2D_Release(desktop_tex);
        }
        IDXGIResource_Release(res);
        IDXGIOutputDuplication_ReleaseFrame(dupl);
        frame_idx++;
    }

    if (actx.thread) {
        WaitForSingleObject(actx.thread, 3000);
        CloseHandle(actx.thread);
    }
    oavx_stream_close(stream);
    oavx_context_destroy(octx);

cleanup:
    free(win_p216_buf);
    if (staging_tex) ID3D11Texture2D_Release(staging_tex);
    if (vp_out) ID3D11VideoProcessorOutputView_Release(vp_out);
    if (nv12_gpu) ID3D11Texture2D_Release(nv12_gpu);
    if (vp) ID3D11VideoProcessor_Release(vp);
    if (vp_enum) ID3D11VideoProcessorEnumerator_Release(vp_enum);
    if (vctx) ID3D11VideoContext_Release(vctx);
    if (vdev) ID3D11VideoDevice_Release(vdev);
    if (dupl) IDXGIOutputDuplication_Release(dupl);
    if (output5) IDXGIOutput5_Release(output5);
    if (output1) IDXGIOutput1_Release(output1);
    if (output) IDXGIOutput_Release(output);
    if (adapter) IDXGIAdapter_Release(adapter);
    if (dxgi_dev) IDXGIDevice_Release(dxgi_dev);
    ID3D11DeviceContext_Release(ctx);
    ID3D11Device_Release(dev);
    FreeLibrary(d3d11_dll);
    return 0;
}

#define OAVX_TRAY_MSG (WM_APP + 1)
#define IDM_TRAY_TOGGLE 1001
#define IDM_TRAY_MODE_LAN 1002
#define IDM_TRAY_MODE_CLOUD 1003
#define IDM_TRAY_AUDIO 1004
#define IDM_TRAY_DISP_0 1010
#define IDM_TRAY_DISP_1 1011
#define IDM_TRAY_DISP_2 1012
#define IDM_TRAY_EXIT 1099

static openavx_capture_cfg_t g_tray_cfg;
static HANDLE g_tray_worker = NULL;

static DWORD WINAPI win32_tray_worker(LPVOID arg) {
    (void)arg;
    run_win32_capture(&g_tray_cfg);
    return 0;
}

static void win32_tray_stop_worker(void) {
    g_cap_running = 0;
    if (g_tray_worker) {
        WaitForSingleObject(g_tray_worker, 4000);
        CloseHandle(g_tray_worker);
        g_tray_worker = NULL;
    }
}

static LRESULT CALLBACK win32_tray_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == OAVX_TRAY_MSG && (lp == WM_RBUTTONUP || lp == WM_LBUTTONUP)) {
        POINT pt;
        GetCursorPos(&pt);
        HMENU menu = CreatePopupMenu();
        AppendMenuA(menu, MF_STRING, IDM_TRAY_TOGGLE, g_tray_worker ? "Stop Capture" : "Start Capture");
        AppendMenuA(menu, MF_SEPARATOR, 0, NULL);
        AppendMenuA(menu, MF_STRING | (g_tray_cfg.mode == OAVX_CAP_MODE_LAN ? MF_CHECKED : 0), IDM_TRAY_MODE_LAN,
                    "Mode: LAN (SpeedHQ + TCP)");
        AppendMenuA(menu, MF_STRING | (g_tray_cfg.mode == OAVX_CAP_MODE_CLOUD ? MF_CHECKED : 0), IDM_TRAY_MODE_CLOUD,
                    "Mode: Cloud (H.264 + RUDP)");
        AppendMenuA(menu, MF_STRING | (g_tray_cfg.audio_enabled ? MF_CHECKED : 0), IDM_TRAY_AUDIO, "System Audio");
        AppendMenuA(menu, MF_SEPARATOR, 0, NULL);
        AppendMenuA(menu, MF_STRING | (g_tray_cfg.display_index == 0 ? MF_CHECKED : 0), IDM_TRAY_DISP_0, "Monitor 0");
        AppendMenuA(menu, MF_STRING | (g_tray_cfg.display_index == 1 ? MF_CHECKED : 0), IDM_TRAY_DISP_1, "Monitor 1");
        AppendMenuA(menu, MF_STRING | (g_tray_cfg.display_index == 2 ? MF_CHECKED : 0), IDM_TRAY_DISP_2, "Monitor 2");
        AppendMenuA(menu, MF_SEPARATOR, 0, NULL);
        AppendMenuA(menu, MF_STRING, IDM_TRAY_EXIT, "Exit");
        SetForegroundWindow(hwnd);
        TrackPopupMenu(menu, TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd, NULL);
        DestroyMenu(menu);
        return 0;
    }
    if (msg == WM_COMMAND) {
        UINT id = LOWORD(wp);
        if (id == IDM_TRAY_TOGGLE) {
            if (g_tray_worker) {
                win32_tray_stop_worker();
            } else {
                g_cap_running = 1;
                g_tray_worker = CreateThread(NULL, 0, win32_tray_worker, NULL, 0, NULL);
            }
        } else if (id == IDM_TRAY_MODE_LAN) {
            g_tray_cfg.mode = OAVX_CAP_MODE_LAN;
        } else if (id == IDM_TRAY_MODE_CLOUD) {
            g_tray_cfg.mode = OAVX_CAP_MODE_CLOUD;
        } else if (id == IDM_TRAY_AUDIO) {
            g_tray_cfg.audio_enabled = !g_tray_cfg.audio_enabled;
        } else if (id >= IDM_TRAY_DISP_0 && id <= IDM_TRAY_DISP_2) {
            g_tray_cfg.display_index = (int)(id - IDM_TRAY_DISP_0);
        } else if (id == IDM_TRAY_EXIT) {
            win32_tray_stop_worker();
            PostQuitMessage(0);
        }
        return 0;
    }
    if (msg == WM_DESTROY) {
        win32_tray_stop_worker();
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

static int run_win32_tray(const openavx_capture_cfg_t *cfg) {
    g_tray_cfg = *cfg;
    WNDCLASSA wc;
    memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc = win32_tray_wndproc;
    wc.hInstance = GetModuleHandleA(NULL);
    wc.lpszClassName = "OpenAVXCaptureTray";
    RegisterClassA(&wc);

    HWND hwnd = CreateWindowExA(0, wc.lpszClassName, "OpenAVX Capture", 0, 0, 0, 0, 0, NULL, NULL, wc.hInstance, NULL);
    NOTIFYICONDATAA nid;
    memset(&nid, 0, sizeof(nid));
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd;
    nid.uID = 1;
    nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    nid.uCallbackMessage = OAVX_TRAY_MSG;
    nid.hIcon = LoadIconA(NULL, IDI_APPLICATION);
    snprintf(nid.szTip, sizeof(nid.szTip), "OpenAVX Capture - %.100s", g_tray_cfg.stream_name);
    Shell_NotifyIconA(NIM_ADD, &nid);

    MSG m;
    while (GetMessageA(&m, NULL, 0, 0) > 0) {
        TranslateMessage(&m);
        DispatchMessageA(&m);
    }
    Shell_NotifyIconA(NIM_DELETE, &nid);
    return 0;
}

#endif /* _WIN32 */

#if defined(__APPLE__)
extern int openavx_capture_macos_run(const char *stream_name, int display_index, bool audio_enabled, bool cloud_mode,
                                     const char *passphrase, int fps, volatile int *external_running);
extern int openavx_capture_macos_tray(const char *stream_name, int display_index, bool audio_enabled, bool cloud_mode,
                                      const char *passphrase, int fps);
#endif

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
        } else if (strcmp(argv[i], "--tray") == 0) {
            cfg.tray = true;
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

#if defined(_WIN32)
    if (cfg.tray) {
        return run_win32_tray(&cfg);
    }
    return run_win32_capture(&cfg);
#elif defined(__APPLE__)
    if (cfg.tray) {
        return openavx_capture_macos_tray(cfg.stream_name, cfg.display_index, cfg.audio_enabled,
                                          cfg.mode == OAVX_CAP_MODE_CLOUD, cfg.passphrase, cfg.fps);
    }
    return openavx_capture_macos_run(cfg.stream_name, cfg.display_index, cfg.audio_enabled,
                                     cfg.mode == OAVX_CAP_MODE_CLOUD, cfg.passphrase, cfg.fps,
                                     (volatile int *)&g_cap_running);
#elif defined(__linux__)
    return run_linux_capture(&cfg);
#else
    oavx_log_write(OAVX_LOG_ERROR, "capture", "Capture backend for this OS is not supported");
    return 1;
#endif
}
