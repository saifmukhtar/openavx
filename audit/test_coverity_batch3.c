/*
 * Reproducer / verification test for Coverity Batch 3 suspected bug:
 *   - CID 1690923: Data race + premature g_opus.probed=true in avx_audio_codec_has_opus (src/avx_audio_codec.c:76,137)
 */
#include <pthread.h>
#include <stdbool.h>
#include <stdio.h>
#include "avx_audio_codec.h"

static pthread_barrier_t g_bar;
static volatile bool g_res[8];

static void *worker(void *arg) {
    int idx = *(int *)arg;
    pthread_barrier_wait(&g_bar);
    g_res[idx] = avx_audio_codec_has_opus();
    return NULL;
}

int main(void) {
    pthread_t th[8];
    int ids[8];
    pthread_barrier_init(&g_bar, NULL, 8);
    for (int i = 0; i < 8; ++i) {
        ids[i] = i;
        pthread_create(&th[i], NULL, worker, &ids[i]);
    }
    for (int i = 0; i < 8; ++i) {
        pthread_join(th[i], NULL);
    }
    pthread_barrier_destroy(&g_bar);

    int t = 0, f = 0;
    for (int i = 0; i < 8; ++i) {
        if (g_res[i]) t++;
        else f++;
    }
    printf("avx_audio_codec_has_opus() across 8 concurrent threads: true=%d false=%d\n", t, f);
    if (t > 0 && f > 0) {
        printf("RESULT CID 1690923: REPRODUCED INCONSISTENT RETURN (premature probed=true)\n");
        return 1;
    }
    return 0;
}
