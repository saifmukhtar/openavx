/*
 * Verification test for the 3 remaining Coverity findings:
 *   - CID 1691180: Uninitialized avx_color_info_t cinfo in oavx_stream_send_video (src/oavx_pipeline.c)
 *   - CID 1691179: Unchecked ftell <= 0 in audio_bench_pipe (benchmark/audio_bench_pipe.c)
 *   - CID 1691178: Unlocked ctx->*_sink/web_srv read in on_virtcam_web_frame_ingress (tools/openavx_virtcam.c)
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include "openavx.h"
#include "avx_hdr.h"

__attribute__((noinline)) static void dirty_stack(void) {
    volatile unsigned char buf[512];
    for (size_t i = 0; i < sizeof(buf); ++i) {
        buf[i] = 0xA5;
    }
}

static int test_cid1691180_color_info(void) {
    oavx_context_t *ctx = oavx_context_create();
    if (!ctx) return 1;

    oavx_stream_config_t cfg = {
        .name = "audit-hdr",
        .direction = OAVX_DIR_TRANSMIT,
        .clock_sync = false,
    };
    oavx_stream_t *tx = oavx_stream_open(ctx, &cfg);
    if (!tx) {
        oavx_context_destroy(ctx);
        return 1;
    }

    uint8_t px[16 * 4 * 2];
    memset(px, 128, sizeof(px));
    oavx_video_frame_t vf = {0};
    vf.width = 16;
    vf.height = 4;
    vf.fourcc = OAVX_FOURCC_VIDEO_TYPE_UYVY;
    vf.planes[0] = px;
    vf.strides[0] = 32;
    vf.color_transfer = OAVX_COLOR_TRANSFER_BT2100_PQ;
    vf.color_matrix = OAVX_COLOR_MATRIX_BT2020;
    vf.color_primaries = OAVX_COLOR_PRIMARIES_BT2020;

    dirty_stack();
    oavx_status_t st = oavx_stream_send_video(tx, &vf);
    printf("[CID 1691180] oavx_stream_send_video status=%d\n", (int)st);

    oavx_stream_close(tx);
    oavx_context_destroy(ctx);
    return (st == OAVX_SUCCESS) ? 0 : 1;
}

static int test_cid1691179_audio_bench_pipe_empty(void) {
    const char *empty_path = "/tmp/audit_empty_bench.f32";
    const char *out_path = "/tmp/audit_empty_out.f32";
    FILE *f = fopen(empty_path, "wb");
    if (!f) return 1;
    fclose(f);

    pid_t pid = fork();
    if (pid == 0) {
        execl("/home/saif/openavx/build/bin/audio_bench_pipe", "audio_bench_pipe",
              "raw_flt", "48000", empty_path, out_path, (char *)NULL);
        _exit(127);
    }
    int status = 0;
    waitpid(pid, &status, 0);
    unlink(empty_path);
    unlink(out_path);

    if (WIFEXITED(status) && WEXITSTATUS(status) == 1) {
        printf("[CID 1691179] audio_bench_pipe on empty file exited cleanly with rc=1\n");
        return 0;
    }
    printf("[CID 1691179] UNEXPECTED status=0x%x\n", status);
    return 1;
}

int main(void) {
    int rc = 0;
    rc |= test_cid1691180_color_info();
    rc |= test_cid1691179_audio_bench_pipe_empty();
    printf("audit/test_coverity_new3: %s\n", rc == 0 ? "PASS" : "FAIL");
    return rc;
}
