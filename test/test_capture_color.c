/*
 * SPDX-License-Identifier: AGPL-3.0-or-later WITH Classpath-exception-2.0
 * Copyright (c) 2026 Saif Mukhtar
 *
 * OpenAVX - Open Audio-Video eXchange
 * test/test_capture_color.c - Unit tests for capture colorimetry mapping helpers
 */

#include <assert.h>
#include <stdio.h>

#include "avx_color.h"
#include "openavx_capture_color.h"

static void test_dxgi_colorimetry(void) {
    uint8_t tr = 0xFF, mx = 0xFF, pr = 0xFF;

    /* SDR BT.709 */
    oavx_capture_color_from_dxgi(0x00, &tr, &mx, &pr);
    assert(tr == OAVX_COLOR_TRANSFER_SDR);
    assert(mx == OAVX_COLOR_MATRIX_BT709);
    assert(pr == OAVX_COLOR_PRIMARIES_BT709);

    /* HDR10 PQ RGB Full (DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020) */
    oavx_capture_color_from_dxgi(0x0c, &tr, &mx, &pr);
    assert(tr == OAVX_COLOR_TRANSFER_BT2100_PQ);
    assert(mx == OAVX_COLOR_MATRIX_BT2020);
    assert(pr == OAVX_COLOR_PRIMARIES_BT2020);

    /* HDR10 PQ YCbCr Studio (DXGI_COLOR_SPACE_YCBCR_STUDIO_G2084_LEFT_P2020) */
    oavx_capture_color_from_dxgi(0x0d, &tr, &mx, &pr);
    assert(tr == OAVX_COLOR_TRANSFER_BT2100_PQ);
    assert(mx == OAVX_COLOR_MATRIX_BT2020);
    assert(pr == OAVX_COLOR_PRIMARIES_BT2020);

    /* HLG BT.2020 (DXGI_COLOR_SPACE_YCBCR_STUDIO_GHLG_TOPLEFT_P2020) */
    oavx_capture_color_from_dxgi(0x12, &tr, &mx, &pr);
    assert(tr == OAVX_COLOR_TRANSFER_BT2100_HLG);
    assert(mx == OAVX_COLOR_MATRIX_BT2020);
    assert(pr == OAVX_COLOR_PRIMARIES_BT2020);

    /* SDR BT.2020 (DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P2020) */
    oavx_capture_color_from_dxgi(0x11, &tr, &mx, &pr);
    assert(tr == OAVX_COLOR_TRANSFER_SDR);
    assert(mx == OAVX_COLOR_MATRIX_BT2020);
    assert(pr == OAVX_COLOR_PRIMARIES_BT2020);
}

static void test_cv_colorimetry(void) {
    uint8_t tr = 0xFF, mx = 0xFF, pr = 0xFF;

    /* NULL / default -> SDR BT.709 */
    oavx_capture_color_from_cv_keys(NULL, NULL, NULL, &tr, &mx, &pr);
    assert(tr == OAVX_COLOR_TRANSFER_SDR);
    assert(mx == OAVX_COLOR_MATRIX_BT709);
    assert(pr == OAVX_COLOR_PRIMARIES_BT709);

    /* Display P3 SDR */
    oavx_capture_color_from_cv_keys("ITU_R_709_2", "ITU_R_709_2", "P3_D65", &tr, &mx, &pr);
    assert(tr == OAVX_COLOR_TRANSFER_SDR);
    assert(mx == OAVX_COLOR_MATRIX_BT709);
    assert(pr == OAVX_COLOR_PRIMARIES_DCI_P3);

    /* BT.2100 PQ */
    oavx_capture_color_from_cv_keys("SMPTE_ST_2084_PQ", "ITU_R_2020", "ITU_R_2020", &tr, &mx, &pr);
    assert(tr == OAVX_COLOR_TRANSFER_BT2100_PQ);
    assert(mx == OAVX_COLOR_MATRIX_BT2020);
    assert(pr == OAVX_COLOR_PRIMARIES_BT2020);

    /* BT.2100 HLG */
    oavx_capture_color_from_cv_keys("ITU_R_2100_HLG", "ITU_R_2020", "ITU_R_2020", &tr, &mx, &pr);
    assert(tr == OAVX_COLOR_TRANSFER_BT2100_HLG);
    assert(mx == OAVX_COLOR_MATRIX_BT2020);
    assert(pr == OAVX_COLOR_PRIMARIES_BT2020);
}

#if defined(__linux__)
static void test_spa_colorimetry(void) {
    uint8_t tr = 0xFF, mx = 0xFF, pr = 0xFF;

    oavx_capture_color_from_spa(SPA_VIDEO_TRANSFER_UNKNOWN, SPA_VIDEO_COLOR_MATRIX_UNKNOWN,
                                SPA_VIDEO_COLOR_PRIMARIES_UNKNOWN, &tr, &mx, &pr);
    assert(tr == OAVX_COLOR_TRANSFER_SDR);
    assert(mx == OAVX_COLOR_MATRIX_BT709);
    assert(pr == OAVX_COLOR_PRIMARIES_BT709);

    oavx_capture_color_from_spa(SPA_VIDEO_TRANSFER_SMPTE2084, SPA_VIDEO_COLOR_MATRIX_BT2020,
                                SPA_VIDEO_COLOR_PRIMARIES_BT2020, &tr, &mx, &pr);
    assert(tr == OAVX_COLOR_TRANSFER_BT2100_PQ);
    assert(mx == OAVX_COLOR_MATRIX_BT2020);
    assert(pr == OAVX_COLOR_PRIMARIES_BT2020);

    oavx_capture_color_from_spa(SPA_VIDEO_TRANSFER_ARIB_STD_B67, SPA_VIDEO_COLOR_MATRIX_BT2020,
                                SPA_VIDEO_COLOR_PRIMARIES_BT2020, &tr, &mx, &pr);
    assert(tr == OAVX_COLOR_TRANSFER_BT2100_HLG);
    assert(mx == OAVX_COLOR_MATRIX_BT2020);
    assert(pr == OAVX_COLOR_PRIMARIES_BT2020);

    oavx_capture_color_from_spa(SPA_VIDEO_TRANSFER_SRGB, SPA_VIDEO_COLOR_MATRIX_RGB,
                                SPA_VIDEO_COLOR_PRIMARIES_SMPTEEG432, &tr, &mx, &pr);
    assert(tr == OAVX_COLOR_TRANSFER_SDR);
    assert(mx == OAVX_COLOR_MATRIX_BT709);
    assert(pr == OAVX_COLOR_PRIMARIES_DCI_P3);
}
#endif

static void test_p010_to_p216(void) {
    /* 4x4 P010 with padded strides (Y stride=16 bytes, UV stride=16 bytes) */
    uint8_t src_y[4 * 16];
    uint8_t src_uv[2 * 16];
    uint8_t dst_p216[4 * 4 * 4];
    memset(src_y, 0, sizeof(src_y));
    memset(src_uv, 0, sizeof(src_uv));
    memset(dst_p216, 0, sizeof(dst_p216));

    for (uint32_t y = 0; y < 4; ++y) {
        uint16_t *yr = (uint16_t *)(void *)(src_y + y * 16U);
        for (uint32_t x = 0; x < 4; ++x) {
            yr[x] = (uint16_t)((100U + y * 10U + x) << 6);
        }
    }
    for (uint32_t cy = 0; cy < 2; ++cy) {
        uint16_t *uvr = (uint16_t *)(void *)(src_uv + cy * 16U);
        uvr[0] = (uint16_t)((200U + cy) << 6);
        uvr[1] = (uint16_t)((300U + cy) << 6);
        uvr[2] = (uint16_t)((400U + cy) << 6);
        uvr[3] = (uint16_t)((500U + cy) << 6);
    }

    oavx_capture_p010_to_p216(src_y, 16, src_uv, 16, dst_p216, 4, 4);

    const uint16_t *dy = (const uint16_t *)(const void *)dst_p216;
    const uint16_t *duv = (const uint16_t *)(const void *)(dst_p216 + 4U * 4U * 2U);
    for (uint32_t y = 0; y < 4; ++y) {
        for (uint32_t x = 0; x < 4; ++x) {
            assert(dy[y * 4U + x] == (uint16_t)((100U + y * 10U + x) << 6));
        }
        uint32_t cy = y >> 1;
        assert(duv[y * 4U + 0U] == (uint16_t)((200U + cy) << 6));
        assert(duv[y * 4U + 1U] == (uint16_t)((300U + cy) << 6));
        assert(duv[y * 4U + 2U] == (uint16_t)((400U + cy) << 6));
        assert(duv[y * 4U + 3U] == (uint16_t)((500U + cy) << 6));
    }

    uint8_t dst_core[4 * 4 * 4];
    memset(dst_core, 0, sizeof(dst_core));
    avx_color_p010_to_p216(src_y, 16, src_uv, 16, dst_core, 4, 4);
    assert(memcmp(dst_p216, dst_core, sizeof(dst_core)) == 0);
}

int main(void) {
    test_dxgi_colorimetry();
    test_cv_colorimetry();
#if defined(__linux__)
    test_spa_colorimetry();
#endif
    test_p010_to_p216();
    printf("[PASS] test_capture_color\n");
    return 0;
}
