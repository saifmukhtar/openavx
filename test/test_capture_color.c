/*
 * SPDX-License-Identifier: AGPL-3.0-or-later WITH Classpath-exception-2.0
 * Copyright (c) 2026 Saif Mukhtar
 *
 * OpenAVX - Open Audio-Video eXchange
 * test/test_capture_color.c - Unit tests for capture colorimetry mapping helpers
 */

#include <assert.h>
#include <stdio.h>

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

int main(void) {
    test_dxgi_colorimetry();
    test_cv_colorimetry();
#if defined(__linux__)
    test_spa_colorimetry();
#endif
    printf("[PASS] test_capture_color\n");
    return 0;
}
