/*
 * Reproducer / verification test for Coverity Batch 1 High-impact findings.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "openavx.h"
#include "avx_speedhq.h"
#include "avx_audio.h"

static void test_speedhq_alpha_oob(void) {
    /* Width must be multiple of 16; height=10 tests partial bottom alpha block clamping */
    const int w = 16;
    const int h = 10;

    uint8_t *uyvy = (uint8_t *)malloc((size_t)w * h * 2);
    uint8_t *alpha = (uint8_t *)malloc((size_t)w * h);
    uint8_t *out_buf = (uint8_t *)malloc(128 * 1024);
    memset(uyvy, 128, (size_t)w * h * 2);
    memset(alpha, 255, (size_t)w * h);

    size_t out_sz = 0;
    int rc = avx_speedhq_encode_strided_ex(OAVX_FOURCC_VIDEO_TYPE_SHQ4, w, h, uyvy, (size_t)w * 2, alpha,
                                           (size_t)w, 90, out_buf, 128 * 1024, &out_sz);
    printf("SHQ4 18x16 encode rc=%d out_sz=%zu\n", rc, out_sz);

    free(out_buf);
    free(alpha);
    free(uyvy);
}

static void test_audio_resample_simple_edge(void) {
    float in[160];
    float out[320];
    memset(in, 0, sizeof(in));
    int n = avx_audio_resample_simple(in, 160, 48000, out, 320, 44100, AVX_AUDIO_RESAMPLE_LINEAR);
    printf("avx_audio_resample_simple(48k->44.1k) returned %d\n", n);
}

int main(void) {
    test_audio_resample_simple_edge();
    test_speedhq_alpha_oob();
    printf("ALL_TESTS_FINISHED\n");
    return 0;
}
