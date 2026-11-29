/*
 * SPDX-License-Identifier: AGPL-3.0-or-later WITH Classpath-exception-2.0
 * Copyright (c) 2026 Saif Mukhtar
 */

#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include "openavx.h"

int avx_speedhq_encode_strided_ex(uint32_t fourcc, int width, int height, const uint8_t *uyvy_data, size_t uyvy_stride,
                                  const uint8_t *alpha_data, size_t alpha_stride, uint8_t quality, uint8_t *out_buf,
                                  size_t out_max, size_t *out_size);
int avx_speedhq_decode(int width, int height, const uint8_t *shq_data, size_t shq_size, uint8_t *uyvy_out);
void avx_simd_fdct_8x8(const int16_t in[64], int16_t out[64]);
void avx_simd_idct_8x8_put(const int16_t in[64], uint8_t *dest, int stride);

int main(void) {
    uint8_t uyvy_in[16 * 16 * 2];
    uint8_t uyvy_out[16 * 16 * 2];
    for (int y = 0; y < 16; ++y) {
        for (int x = 0; x < 16; x += 2) {
            uint8_t y0 = ((x ^ y) & 1) ? 235 : 16;
            uint8_t y1 = (((x + 1) ^ y) & 1) ? 235 : 16;
            int idx = (y * 16 + x) * 2;
            uyvy_in[idx + 0] = 128; /* U */
            uyvy_in[idx + 1] = y0;
            uyvy_in[idx + 2] = 128; /* V */
            uyvy_in[idx + 3] = y1;
        }
    }
    uint8_t pkt[65536];
    size_t pkt_sz = 0;
    int rc_e = avx_speedhq_encode_strided_ex(OAVX_FOURCC_VIDEO_TYPE_SHQ2, 16, 16, uyvy_in, 32, NULL, 0, 96, pkt,
                                             sizeof(pkt), &pkt_sz);
    int rc_d = avx_speedhq_decode(16, 16, pkt, pkt_sz, uyvy_out);
    printf("rc_e=%d pkt_sz=%zu rc_d=%d\n", rc_e, pkt_sz, rc_d);
    int max_y_err = 0, max_uv_err = 0;
    for (int i = 0; i < 16 * 16; ++i) {
        int dy = (int)uyvy_out[i * 2 + 1] - (int)uyvy_in[i * 2 + 1];
        int duv = (int)uyvy_out[i * 2 + 0] - (int)uyvy_in[i * 2 + 0];
        if (dy < 0) dy = -dy;
        if (duv < 0) duv = -duv;
        if (dy > max_y_err) max_y_err = dy;
        if (duv > max_uv_err) max_uv_err = duv;
    }
    printf("max_y_err=%d max_uv_err=%d\n", max_y_err, max_uv_err);
    printf("row0_out_Y: %u %u %u %u %u %u %u %u\n", uyvy_out[1], uyvy_out[3], uyvy_out[5], uyvy_out[7], uyvy_out[9],
           uyvy_out[11], uyvy_out[13], uyvy_out[15]);
    printf("row0_out_U_V: %u %u %u %u\n", uyvy_out[0], uyvy_out[2], uyvy_out[4], uyvy_out[6]);

    int16_t blk_in[64], dct[64];
    uint8_t pix_out[64];
    for (int y = 0; y < 8; ++y)
        for (int x = 0; x < 8; ++x)
            blk_in[y * 8 + x] = ((x ^ y) & 1) ? 235 : 16;
    avx_simd_fdct_8x8(blk_in, dct);
    avx_simd_idct_8x8_put(dct, pix_out, 8);
    printf("direct_fdct_idct row0: %u %u %u %u (dct[0]=%d dct[63]=%d)\n", pix_out[0], pix_out[1], pix_out[2],
           pix_out[3], dct[0], dct[63]);
    return 0;
}
