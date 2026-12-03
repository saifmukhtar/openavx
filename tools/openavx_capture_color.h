/*
 * SPDX-License-Identifier: AGPL-3.0-or-later WITH Classpath-exception-2.0
 * Copyright (c) 2026 Saif Mukhtar
 *
 * OpenAVX - Open Audio-Video eXchange
 * tools/openavx_capture_color.h - Shared capture colorimetry mapping helpers
 */

#ifndef OPENAVX_CAPTURE_COLOR_H
#define OPENAVX_CAPTURE_COLOR_H

#include <stdint.h>
#include <string.h>

#include "openavx.h"

#ifdef __cplusplus
extern "C" {
#endif

#if defined(__linux__)
#include <spa/param/video/color.h>

static inline void oavx_capture_color_from_spa(enum spa_video_transfer_function transfer,
                                               enum spa_video_color_matrix matrix,
                                               enum spa_video_color_primaries primaries,
                                               uint8_t *out_transfer,
                                               uint8_t *out_matrix,
                                               uint8_t *out_primaries) {
    uint8_t tr = OAVX_COLOR_TRANSFER_SDR;
    if (transfer == SPA_VIDEO_TRANSFER_ARIB_STD_B67) {
        tr = OAVX_COLOR_TRANSFER_BT2100_HLG;
    } else if (transfer == SPA_VIDEO_TRANSFER_SMPTE2084) {
        tr = OAVX_COLOR_TRANSFER_BT2100_PQ;
    }

    uint8_t mx = OAVX_COLOR_MATRIX_BT709;
    if (matrix == SPA_VIDEO_COLOR_MATRIX_BT2020) {
        mx = OAVX_COLOR_MATRIX_BT2020;
    }

    uint8_t pr = OAVX_COLOR_PRIMARIES_BT709;
    if (primaries == SPA_VIDEO_COLOR_PRIMARIES_BT2020) {
        pr = OAVX_COLOR_PRIMARIES_BT2020;
    } else if (primaries == SPA_VIDEO_COLOR_PRIMARIES_SMPTERP431 ||
               primaries == SPA_VIDEO_COLOR_PRIMARIES_SMPTEEG432) {
        pr = OAVX_COLOR_PRIMARIES_DCI_P3;
    }

    if (out_transfer) *out_transfer = tr;
    if (out_matrix) *out_matrix = mx;
    if (out_primaries) *out_primaries = pr;
}
#endif /* __linux__ */

/* Maps DXGI_COLOR_SPACE_TYPE numeric values (dxgicommon.h) to OpenAVX colorimetry enums. */
static inline void oavx_capture_color_from_dxgi(uint32_t dxgi_color_space,
                                                uint8_t *out_transfer,
                                                uint8_t *out_matrix,
                                                uint8_t *out_primaries) {
    uint8_t tr = OAVX_COLOR_TRANSFER_SDR;
    uint8_t mx = OAVX_COLOR_MATRIX_BT709;
    uint8_t pr = OAVX_COLOR_PRIMARIES_BT709;

    switch (dxgi_color_space) {
        case 0x0c: /* DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020 */
        case 0x0d: /* DXGI_COLOR_SPACE_YCBCR_STUDIO_G2084_LEFT_P2020 */
        case 0x0e: /* DXGI_COLOR_SPACE_RGB_STUDIO_G2084_NONE_P2020 */
        case 0x10: /* DXGI_COLOR_SPACE_YCBCR_STUDIO_G2084_TOPLEFT_P2020 */
            tr = OAVX_COLOR_TRANSFER_BT2100_PQ;
            mx = OAVX_COLOR_MATRIX_BT2020;
            pr = OAVX_COLOR_PRIMARIES_BT2020;
            break;
        case 0x12: /* DXGI_COLOR_SPACE_YCBCR_STUDIO_GHLG_TOPLEFT_P2020 */
        case 0x13: /* DXGI_COLOR_SPACE_YCBCR_FULL_GHLG_TOPLEFT_P2020 */
            tr = OAVX_COLOR_TRANSFER_BT2100_HLG;
            mx = OAVX_COLOR_MATRIX_BT2020;
            pr = OAVX_COLOR_PRIMARIES_BT2020;
            break;
        case 0x03: /* DXGI_COLOR_SPACE_RGB_STUDIO_G22_NONE_P2020 */
        case 0x0a: /* DXGI_COLOR_SPACE_YCBCR_STUDIO_G22_LEFT_P2020 */
        case 0x0b: /* DXGI_COLOR_SPACE_YCBCR_FULL_G22_LEFT_P2020 */
        case 0x0f: /* DXGI_COLOR_SPACE_YCBCR_STUDIO_G22_TOPLEFT_P2020 */
        case 0x11: /* DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P2020 */
        case 0x15: /* DXGI_COLOR_SPACE_RGB_STUDIO_G24_NONE_P2020 */
        case 0x17: /* DXGI_COLOR_SPACE_YCBCR_STUDIO_G24_LEFT_P2020 */
        case 0x18: /* DXGI_COLOR_SPACE_YCBCR_STUDIO_G24_TOPLEFT_P2020 */
            tr = OAVX_COLOR_TRANSFER_SDR;
            mx = OAVX_COLOR_MATRIX_BT2020;
            pr = OAVX_COLOR_PRIMARIES_BT2020;
            break;
        default:
            break;
    }

    if (out_transfer) *out_transfer = tr;
    if (out_matrix) *out_matrix = mx;
    if (out_primaries) *out_primaries = pr;
}

/* Maps CoreVideo kCVImageBuffer* attachment string values to OpenAVX colorimetry enums. */
static inline void oavx_capture_color_from_cv_keys(const char *transfer_key,
                                                   const char *matrix_key,
                                                   const char *primaries_key,
                                                   uint8_t *out_transfer,
                                                   uint8_t *out_matrix,
                                                   uint8_t *out_primaries) {
    uint8_t tr = OAVX_COLOR_TRANSFER_SDR;
    if (transfer_key) {
        if (strcmp(transfer_key, "ITU_R_2100_HLG") == 0) {
            tr = OAVX_COLOR_TRANSFER_BT2100_HLG;
        } else if (strcmp(transfer_key, "SMPTE_ST_2084_PQ") == 0) {
            tr = OAVX_COLOR_TRANSFER_BT2100_PQ;
        }
    }

    uint8_t mx = OAVX_COLOR_MATRIX_BT709;
    if (matrix_key && strcmp(matrix_key, "ITU_R_2020") == 0) {
        mx = OAVX_COLOR_MATRIX_BT2020;
    }

    uint8_t pr = OAVX_COLOR_PRIMARIES_BT709;
    if (primaries_key) {
        if (strcmp(primaries_key, "ITU_R_2020") == 0) {
            pr = OAVX_COLOR_PRIMARIES_BT2020;
        } else if (strcmp(primaries_key, "P3_D65") == 0 ||
                   strcmp(primaries_key, "DCI_P3") == 0) {
            pr = OAVX_COLOR_PRIMARIES_DCI_P3;
        }
    }

    if (out_transfer) *out_transfer = tr;
    if (out_matrix) *out_matrix = mx;
    if (out_primaries) *out_primaries = pr;
}

/* Converts semi-planar 10-bit 4:2:0 P010 (MSB-aligned uint16_t Y + interleaved UV)
 * into contiguous semi-planar 16-bit 4:2:2 P216 (Y plane + vertical-upsampled UV plane).
 * dst_p216 must hold at least (size_t)width * height * 4 bytes. */
static inline void oavx_capture_p010_to_p216(const uint8_t *src_y,
                                             size_t src_y_stride,
                                             const uint8_t *src_uv,
                                             size_t src_uv_stride,
                                             uint8_t *dst_p216,
                                             uint32_t width,
                                             uint32_t height) {
    if (!src_y || !src_uv || !dst_p216 || width == 0 || height == 0) return;
    size_t row_bytes = (size_t)width * 2U;
    uint8_t *dst_uv = dst_p216 + row_bytes * (size_t)height;
    for (uint32_t y = 0; y < height; ++y) {
        memcpy(dst_p216 + (size_t)y * row_bytes, src_y + (size_t)y * src_y_stride, row_bytes);
        memcpy(dst_uv + (size_t)y * row_bytes, src_uv + (size_t)(y >> 1) * src_uv_stride, row_bytes);
    }
}

#ifdef __cplusplus
}
#endif

#endif /* OPENAVX_CAPTURE_COLOR_H */
