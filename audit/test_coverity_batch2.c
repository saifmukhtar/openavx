/*
 * Reproducer / verification tests for Coverity Batch 2 suspected bugs:
 *   - CID 1690860: Double lock / mutex leak in avx_web_server_worker (src/avx_web.c:2136)
 *   - CID 1690848: Untrusted loop bound / uint64_t wraparound OOB in avx_web_server_worker (src/avx_web.c:2028-2047)
 */
#include <arpa/inet.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

#include "avx_web.h"

static int connect_loopback(uint16_t port) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

static int run_cid1690860_child(void) {
    alarm(2);
    avx_web_server_config_t cfg = {
        .port = 0,
        .stream_name = "audit-431",
        .codec = AVX_RTSP_CODEC_H264,
    };
    avx_web_server_t *srv = avx_web_server_create(&cfg);
    if (!srv) return 2;
    uint16_t port = avx_web_server_get_port(srv);

    int fd = connect_loopback(port);
    if (fd < 0) return 3;

    /* Fill req_buf (16384 bytes) without "\r\n\r\n" to trigger HTTP 431 + continue; */
    char junk[16384];
    memset(junk, 'A', sizeof(junk));
    size_t sent = 0;
    while (sent < sizeof(junk)) {
        ssize_t n = send(fd, junk + sent, sizeof(junk) - sent, 0);
        if (n <= 0) break;
        sent += (size_t)n;
    }

    char resp[512] = {0};
    ssize_t r = recv(fd, resp, sizeof(resp) - 1, 0);
    printf("[CID 1690860] received %zd bytes: %.40s\n", r, r > 0 ? resp : "");
    close(fd);

    /* Give worker a moment to loop around and try to re-acquire srv->lock */
    usleep(100000);

    /* This blocks forever if avx_web_server_worker leaked srv->lock on continue; */
    int cnt = avx_web_server_get_client_count(srv);
    printf("[CID 1690860] get_client_count returned %d (NO DEADLOCK)\n", cnt);
    avx_web_server_destroy(srv);
    return 0;
}

static int run_cid1690848_child(void) {
    alarm(2);
    avx_web_server_config_t cfg = {
        .port = 0,
        .stream_name = "audit-ws",
        .codec = AVX_RTSP_CODEC_H264,
    };
    avx_web_server_t *srv = avx_web_server_create(&cfg);
    if (!srv) return 2;
    uint16_t port = avx_web_server_get_port(srv);

    int fd = connect_loopback(port);
    if (fd < 0) return 3;

    const char *ws_req =
        "GET /ws HTTP/1.1\r\n"
        "Host: 127.0.0.1\r\n"
        "Upgrade: websocket\r\n"
        "Connection: Upgrade\r\n"
        "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
        "Sec-WebSocket-Version: 13\r\n\r\n";
    send(fd, ws_req, strlen(ws_req), 0);

    char resp[512] = {0};
    ssize_t r = recv(fd, resp, sizeof(resp) - 1, 0);
    printf("[CID 1690848] WS handshake: %.36s\n", r > 0 ? resp : "");

    /*
     * Send 14-byte masked binary frame with 64-bit payload_len = 0xFFFFFFFFFFFFFFF8:
     *   header_len = 14
     *   header_len + payload_len = 6 (64-bit wraparound) < c->ws_len (14)
     * Triggers out-of-bounds heap write in mask-unmask loop.
     */
    uint8_t frame[14] = {
        0x82, 0xFF,
        0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xF8,
        0x11, 0x22, 0x33, 0x44
    };
    send(fd, frame, sizeof(frame), 0);

    usleep(200000);
    close(fd);
    avx_web_server_destroy(srv);
    return 0;
}

int main(void) {
    int status = 0;

    pid_t p1 = fork();
    if (p1 == 0) _exit(run_cid1690860_child());
    waitpid(p1, &status, 0);
    if (WIFSIGNALED(status) && WTERMSIG(status) == SIGALRM) {
        printf("RESULT CID 1690860: REPRODUCED DEADLOCK (killed by SIGALRM timeout)\n");
    } else if (WIFEXITED(status) && WEXITSTATUS(status) == 0) {
        printf("RESULT CID 1690860: NOT REPRODUCED (exited 0)\n");
    } else {
        printf("RESULT CID 1690860: status=0x%x\n", status);
    }

    pid_t p2 = fork();
    if (p2 == 0) _exit(run_cid1690848_child());
    waitpid(p2, &status, 0);
    if (WIFSIGNALED(status)) {
        printf("RESULT CID 1690848: REPRODUCED CRASH/HANG (signal=%d)\n", WTERMSIG(status));
    } else if (WIFEXITED(status) && WEXITSTATUS(status) != 0) {
        printf("RESULT CID 1690848: REPRODUCED CRASH (exit=%d, e.g. ASan)\n", WEXITSTATUS(status));
    } else {
        printf("RESULT CID 1690848: NOT REPRODUCED (exited 0)\n");
    }

    return 0;
}
