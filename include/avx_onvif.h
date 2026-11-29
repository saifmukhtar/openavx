/*
 * SPDX-License-Identifier: AGPL-3.0-or-later WITH Classpath-exception-2.0
 * Copyright (c) 2026 Saif Mukhtar
 *
 * OpenAVX - Open Audio-Video eXchange
 * include/avx_onvif.h - ONVIF Profile S/T Discovery, Stream URI & PTZ Control
 */

#ifndef AVX_ONVIF_H
#define AVX_ONVIF_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "openavx.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct avx_onvif_device_t {
    char xaddr[512];
    char name[128];
    char hardware[128];
    char ip[64];
    uint8_t reserved[32]; /* ABI forward-compatibility padding */
} avx_onvif_device_t;

typedef struct avx_onvif_media_info_t {
    char media_xaddr[512];
    char ptz_xaddr[512];
    char profile_token[128];
    char rtsp_uri[512];
    bool has_ptz;
    uint8_t reserved[32]; /* ABI forward-compatibility padding */
} avx_onvif_media_info_t;

/**
 * Discovers ONVIF devices on the local network via WS-Discovery (239.255.255.250:3702).
 * Returns the number of discovered devices (>= 0), or -1 on socket error.
 */
OPENAVX_API int avx_onvif_discover(avx_onvif_device_t *out_devices, int max_devices, int timeout_ms);

/**
 * Sends a WS-Discovery Probe to a specific IPv4 address/port (useful for unicast/loopback testing).
 */
OPENAVX_API int avx_onvif_discover_to(const char *probe_ip, uint16_t probe_port, avx_onvif_device_t *out_devices,
                                      int max_devices, int timeout_ms);

/**
 * Queries ONVIF GetCapabilities -> GetProfiles -> GetStreamUri for a camera.
 * If user/pass are provided, injects credentials into out_info->rtsp_uri if absent.
 * Returns 0 on success, -1 on failure.
 */
OPENAVX_API int avx_onvif_get_stream_uri(const char *device_xaddr, const char *user, const char *pass,
                                         int profile_index, avx_onvif_media_info_t *out_info, int timeout_ms);

/**
 * Sends ONVIF PTZ ContinuousMove command (speeds clamped to [-1.0, 1.0]).
 */
OPENAVX_API int avx_onvif_ptz_continuous_move(const char *ptz_xaddr, const char *profile_token, const char *user,
                                              const char *pass, float pan_speed, float tilt_speed, float zoom_speed,
                                              int timeout_ms);

/**
 * Sends ONVIF PTZ AbsoluteMove command (positions clamped to [-1.0, 1.0] / [0.0, 1.0]).
 */
OPENAVX_API int avx_onvif_ptz_absolute_move(const char *ptz_xaddr, const char *profile_token, const char *user,
                                            const char *pass, float pan, float tilt, float zoom, int timeout_ms);

/**
 * Sends ONVIF PTZ Stop command.
 */
OPENAVX_API int avx_onvif_ptz_stop(const char *ptz_xaddr, const char *profile_token, const char *user, const char *pass,
                                   bool stop_pan_tilt, bool stop_zoom, int timeout_ms);

/**
 * Sends ONVIF PTZ GotoPreset command.
 */
OPENAVX_API int avx_onvif_ptz_goto_preset(const char *ptz_xaddr, const char *profile_token, const char *user,
                                          const char *pass, const char *preset_token, int timeout_ms);

#ifdef __cplusplus
}
#endif

#endif /* AVX_ONVIF_H */
