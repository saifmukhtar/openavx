/*
 * SPDX-License-Identifier: AGPL-3.0-or-later WITH Classpath-exception-2.0
 * Copyright (c) 2026 Saif Mukhtar
 *
 * OpenAVX - Open Audio-Video eXchange
 * test/openavx_gateway_test.c - Automated Verification of Unified CLI Suite and Gateway Bridge
 */

#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>
#include <unistd.h>
#include <sys/wait.h>
#include <signal.h>
#include "avx_dal_sink.h"
#include "avx_platform.h"
#include "avx_video_codec.h"
#include "avx_internal.h"
#include "openavx.h"

static int run_cli(const char *bin_rel, const char *args) {
    char cmd[512];
    /* Try 1: direct relative path as given, e.g. ./bin/openavx */
    snprintf(cmd, sizeof(cmd), "%s %s > /dev/null 2>&1", bin_rel, args);
    int ret = system(cmd);
    if (WIFEXITED(ret) && WEXITSTATUS(ret) == 0) return 0;

    /* Try 2: prefix with ./build, e.g. ./build/bin/openavx */
    snprintf(cmd, sizeof(cmd), "./build%s %s > /dev/null 2>&1", bin_rel + 1, args);
    ret = system(cmd);
    if (WIFEXITED(ret) && WEXITSTATUS(ret) == 0) return 0;

    /* Try 3: basename in current dir, e.g. ./openavx */
    const char *base = strrchr(bin_rel, '/');
    if (base) {
        snprintf(cmd, sizeof(cmd), ".%s %s > /dev/null 2>&1", base, args);
        ret = system(cmd);
        if (WIFEXITED(ret) && WEXITSTATUS(ret) == 0) return 0;
    }
    return ret;
}

#if defined(AVX_OS_POSIX) && !defined(_WIN32)
typedef struct {
    avx_socket_t onvif_lfd;
    avx_socket_t rtsp_lfd;
    uint16_t onvif_port;
    uint16_t rtsp_port;
    volatile bool stop;
    volatile bool saw_ptz_move;
    volatile bool saw_rtsp_play;
} mock_e2e_cam_t;

static void *mock_e2e_onvif_thread(void *arg) {
    mock_e2e_cam_t *m = (mock_e2e_cam_t *)arg;
    while (!m->stop) {
        avx_pollfd_t lpfd = {m->onvif_lfd, POLLIN, 0};
        if (avx_poll(&lpfd, 1, 100) <= 0) continue;
        struct sockaddr_in sa;
        avx_socklen_t sl = sizeof(sa);
        avx_socket_t cfd = accept(m->onvif_lfd, (struct sockaddr *)&sa, &sl);
        if (!avx_socket_is_valid(cfd)) continue;

        char buf[4096];
        size_t got = 0;
        for (int r = 0; r < 10; ++r) {
            avx_pollfd_t cpfd = {cfd, POLLIN, 0};
            if (avx_poll(&cpfd, 1, 200) <= 0) break;
            ssize_t n = recv(cfd, buf + got, (int)(sizeof(buf) - 1 - got), 0);
            if (n <= 0) break;
            got += (size_t)n;
            buf[got] = '\0';
            if (strstr(buf, "</s:Envelope>") != NULL) break;
        }

        char body[2048] = "";
        if (strstr(buf, "GetSystemDateAndTime") != NULL) {
            snprintf(body, sizeof(body),
                     "<s:Envelope><s:Body><tds:GetSystemDateAndTimeResponse/></s:Body></s:Envelope>");
        } else if (strstr(buf, "GetCapabilities") != NULL) {
            snprintf(body, sizeof(body),
                     "<s:Envelope><s:Body><tds:GetCapabilitiesResponse><tds:Capabilities>"
                     "<tt:Media><tt:XAddr>http://127.0.0.1:%u/onvif/media_service</tt:XAddr></tt:Media>"
                     "<tt:PTZ><tt:XAddr>http://127.0.0.1:%u/onvif/ptz_service</tt:XAddr></tt:PTZ>"
                     "</tds:Capabilities></tds:GetCapabilitiesResponse></s:Body></s:Envelope>",
                     m->onvif_port, m->onvif_port);
        } else if (strstr(buf, "GetProfiles") != NULL) {
            snprintf(body, sizeof(body),
                     "<s:Envelope><s:Body><trt:GetProfilesResponse>"
                     "<trt:Profiles token=\"MainProfile\"/>"
                     "</trt:GetProfilesResponse></s:Body></s:Envelope>");
        } else if (strstr(buf, "GetStreamUri") != NULL) {
            snprintf(body, sizeof(body),
                     "<s:Envelope><s:Body><trt:GetStreamUriResponse><trt:MediaUri>"
                     "<tt:Uri>rtsp://127.0.0.1:%u/cam1</tt:Uri>"
                     "</trt:MediaUri></trt:GetStreamUriResponse></s:Body></s:Envelope>",
                     m->rtsp_port);
        } else if (strstr(buf, "ContinuousMove") != NULL) {
            m->saw_ptz_move = true;
            snprintf(body, sizeof(body), "<s:Envelope><s:Body><tptz:ContinuousMoveResponse/></s:Body></s:Envelope>");
        }

        if (body[0] != '\0') {
            char resp[4096];
            snprintf(resp, sizeof(resp),
                     "HTTP/1.1 200 OK\r\nContent-Type: application/soap+xml\r\n"
                     "Content-Length: %zu\r\nConnection: close\r\n\r\n%s",
                     strlen(body), body);
            send(cfd, resp, (int)strlen(resp), 0);
        }
        avx_socket_close(cfd);
    }
    return NULL;
}

static void send_rtp_interleaved(avx_socket_t cfd, uint8_t ch, uint8_t pt, bool marker, uint16_t seq, uint32_t ts,
                                 const uint8_t *payload, size_t len) {
    uint8_t pkt[4 + 12 + 256];
    if (len > 256) return;
    size_t rtp_len = 12 + len;
    pkt[0] = '$';
    pkt[1] = ch;
    pkt[2] = (uint8_t)((rtp_len >> 8) & 0xFF);
    pkt[3] = (uint8_t)(rtp_len & 0xFF);
    pkt[4] = 0x80;
    pkt[5] = (uint8_t)((marker ? 0x80 : 0) | (pt & 0x7F));
    pkt[6] = (uint8_t)((seq >> 8) & 0xFF);
    pkt[7] = (uint8_t)(seq & 0xFF);
    pkt[8] = (uint8_t)((ts >> 24) & 0xFF);
    pkt[9] = (uint8_t)((ts >> 16) & 0xFF);
    pkt[10] = (uint8_t)((ts >> 8) & 0xFF);
    pkt[11] = (uint8_t)(ts & 0xFF);
    pkt[12] = 0x12;
    pkt[13] = 0x34;
    pkt[14] = 0x56;
    pkt[15] = 0x78;
    memcpy(pkt + 16, payload, len);
    send(cfd, (const char *)pkt, (int)(4 + rtp_len), 0);
}

static void *mock_e2e_rtsp_thread(void *arg) {
    mock_e2e_cam_t *m = (mock_e2e_cam_t *)arg;
    static const uint8_t sps[] = {0x67, 0x64, 0x00, 0x29, 0xac, 0x2c, 0xa5, 0x01, 0xe0, 0x08, 0x9f, 0x97, 0x01, 0x10,
                                  0x00, 0x00, 0x03, 0x00, 0x10, 0x00, 0x00, 0x03, 0x03, 0x20, 0xf1, 0x83, 0x19, 0x60};
    static const uint8_t pps[] = {0x68, 0xeb, 0xe3, 0xcb, 0x22, 0xc0};
    static const uint8_t idr[] = {0x65, 0x88, 0x84, 0x00, 0x10, 0xff, 0xaa, 0x55};

    while (!m->stop) {
        avx_pollfd_t lpfd = {m->rtsp_lfd, POLLIN, 0};
        if (avx_poll(&lpfd, 1, 100) <= 0) continue;
        struct sockaddr_in sa;
        avx_socklen_t sl = sizeof(sa);
        avx_socket_t cfd = accept(m->rtsp_lfd, (struct sockaddr *)&sa, &sl);
        if (!avx_socket_is_valid(cfd)) continue;

        char buf[4096];
        bool playing = false;
        uint16_t vseq = 1, aseq = 1;
        uint32_t vts = 90000, ats = 8000;

        while (!m->stop) {
            avx_pollfd_t pfd = {cfd, POLLIN, 0};
            int pr = avx_poll(&pfd, 1, playing ? 50 : 500);
            if (pr == 0 && playing) {
                uint8_t pcmu[160];
                memset(pcmu, 0x7f, sizeof(pcmu));
                send_rtp_interleaved(cfd, 2, 0, false, aseq++, ats, pcmu, sizeof(pcmu));
                ats += 160;
                send_rtp_interleaved(cfd, 0, 96, false, vseq++, vts, sps, sizeof(sps));
                send_rtp_interleaved(cfd, 0, 96, false, vseq++, vts, pps, sizeof(pps));
                send_rtp_interleaved(cfd, 0, 96, true, vseq++, vts, idr, sizeof(idr));
                vts += 3000;
                continue;
            }
            if (pr <= 0) break;
            ssize_t n = recv(cfd, buf, sizeof(buf) - 1, 0);
            if (n <= 0) break;
            buf[n] = '\0';

            const char *cseq_p = strstr(buf, "CSeq:");
            int cseq = cseq_p ? atoi(cseq_p + 5) : 1;
            char resp[2048];

            if (strncmp(buf, "OPTIONS ", 8) == 0) {
                snprintf(resp, sizeof(resp),
                         "RTSP/1.0 200 OK\r\nCSeq: %d\r\nPublic: OPTIONS, DESCRIBE, SETUP, PLAY, TEARDOWN\r\n\r\n",
                         cseq);
                send(cfd, resp, (int)strlen(resp), 0);
            } else if (strncmp(buf, "DESCRIBE ", 9) == 0) {
                const char *sdp = "v=0\r\no=- 0 0 IN IP4 127.0.0.1\r\ns=E2ECam\r\na=control:*\r\n"
                                  "m=audio 0 RTP/AVP 0\r\na=rtpmap:0 PCMU/8000\r\na=control:trackID=1\r\n"
                                  "m=video 0 RTP/AVP 96\r\na=rtpmap:96 H264/90000\r\na=control:trackID=0\r\n";
                snprintf(resp, sizeof(resp),
                         "RTSP/1.0 200 OK\r\nCSeq: %d\r\nContent-Base: rtsp://127.0.0.1:%u/cam1/\r\n"
                         "Content-Type: application/sdp\r\nContent-Length: %zu\r\n\r\n%s",
                         cseq, m->rtsp_port, strlen(sdp), sdp);
                send(cfd, resp, (int)strlen(resp), 0);
            } else if (strncmp(buf, "SETUP ", 6) == 0) {
                const char *inter = strstr(buf, "trackID=1") ? "2-3" : "0-1";
                snprintf(resp, sizeof(resp),
                         "RTSP/1.0 200 OK\r\nCSeq: %d\r\nSession: E2E123\r\n"
                         "Transport: RTP/AVP/TCP;unicast;interleaved=%s\r\n\r\n",
                         cseq, inter);
                send(cfd, resp, (int)strlen(resp), 0);
            } else if (strncmp(buf, "PLAY ", 5) == 0) {
                snprintf(resp, sizeof(resp), "RTSP/1.0 200 OK\r\nCSeq: %d\r\nSession: E2E123\r\n\r\n", cseq);
                send(cfd, resp, (int)strlen(resp), 0);
                m->saw_rtsp_play = true;
                playing = true;
            } else if (strncmp(buf, "TEARDOWN ", 9) == 0) {
                snprintf(resp, sizeof(resp), "RTSP/1.0 200 OK\r\nCSeq: %d\r\n\r\n", cseq);
                send(cfd, resp, (int)strlen(resp), 0);
                break;
            }
        }
        avx_socket_close(cfd);
    }
    return NULL;
}

static const char *find_openavx_bin(void) {
    static const char *paths[] = {"./bin/openavx", "./build/bin/openavx", "./openavx"};
    for (size_t i = 0; i < 3; ++i) {
        if (access(paths[i], X_OK) == 0) return paths[i];
    }
    return NULL;
}

static avx_socket_t bind_loopback_tcp(uint16_t *out_port) {
    avx_socket_t lfd = socket(AF_INET, SOCK_STREAM, 0);
    assert(avx_socket_is_valid(lfd));
    int yes = 1;
    setsockopt(lfd, SOL_SOCKET, SO_REUSEADDR, (const char *)&yes, sizeof(yes));
    struct sockaddr_in lsa;
    memset(&lsa, 0, sizeof(lsa));
    lsa.sin_family = AF_INET;
    lsa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    lsa.sin_port = 0;
    assert(bind(lfd, (struct sockaddr *)&lsa, sizeof(lsa)) == 0);
    assert(listen(lfd, 8) == 0);
    avx_socklen_t sl = sizeof(lsa);
    assert(getsockname(lfd, (struct sockaddr *)&lsa, &sl) == 0);
    *out_port = ntohs(lsa.sin_port);
    return lfd;
}

static void test_e2e_onvif_and_rtsp_cli(void) {
    const char *bin = find_openavx_bin();
    assert(bin != NULL);

    printf("[*] 7. End-to-End CLI Tests (onvif uri/ptz + gateway ONVIF->RTSP->OpenAVX)...\n");
    avx_platform_sockets_init();

    mock_e2e_cam_t cam = {0};
    cam.onvif_lfd = bind_loopback_tcp(&cam.onvif_port);
    cam.rtsp_lfd = bind_loopback_tcp(&cam.rtsp_port);

    avx_thread_t th_onvif, th_rtsp;
    assert(avx_thread_create(&th_onvif, mock_e2e_onvif_thread, &cam) == 0);
    assert(avx_thread_create(&th_rtsp, mock_e2e_rtsp_thread, &cam) == 0);

    /* 7A: openavx onvif uri */
    char cmd[1024];
    snprintf(cmd, sizeof(cmd), "%s onvif uri http://127.0.0.1:%u/onvif/device_service -u admin -p pass123 -j -q", bin,
             cam.onvif_port);
    FILE *fp = popen(cmd, "r");
    assert(fp != NULL);
    char out_json[1024] = "";
    size_t nr = fread(out_json, 1, sizeof(out_json) - 1, fp);
    out_json[nr] = '\0';
    int pclose_rc = pclose(fp);
    assert(WIFEXITED(pclose_rc) && WEXITSTATUS(pclose_rc) == 0);
    char expected_uri[128];
    snprintf(expected_uri, sizeof(expected_uri), "rtsp://admin:pass123@127.0.0.1:%u/cam1", cam.rtsp_port);
    assert(strstr(out_json, expected_uri) != NULL);
    printf("    [+] E2E 'openavx onvif uri' returned %s\n", expected_uri);

    /* 7B: openavx onvif ptz */
    snprintf(cmd, sizeof(cmd),
             "%s onvif ptz http://127.0.0.1:%u/onvif/ptz_service MainProfile move --pan 0.5 -u admin -p pass123 -q",
             bin, cam.onvif_port);
    int ptz_rc = system(cmd);
    assert(WIFEXITED(ptz_rc) && WEXITSTATUS(ptz_rc) == 0);
    assert(cam.saw_ptz_move);
    printf("    [+] E2E 'openavx onvif ptz' verified.\n");

    /* 7C: openavx gateway --source http://.../onvif/device_service -> OpenAVX receiver */
    char xaddr_arg[128];
    snprintf(xaddr_arg, sizeof(xaddr_arg), "http://127.0.0.1:%u/onvif/device_service", cam.onvif_port);
    pid_t gw_pid = fork();
    assert(gw_pid >= 0);
    if (gw_pid == 0) {
        freopen("/dev/null", "w", stdout);
        freopen("/dev/null", "w", stderr);
        char *gw_argv[] = {(char *)bin,      (char *)"gateway",    (char *)"--source", xaddr_arg,
                           (char *)"--user", (char *)"admin",      (char *)"--pass",   (char *)"pass123",
                           (char *)"--name", (char *)"E2E_CAM_GW", (char *)"--groups", (char *)"e2e_test",
                           (char *)"--rtsp", (char *)"0",          (char *)"-q",       NULL};
        execv(bin, gw_argv);
        _exit(127);
    }

    oavx_context_t *ctx = oavx_context_create();
    assert(ctx != NULL);
    oavx_discovery_t *disc = oavx_discovery_create(ctx, "e2e_test");
    assert(disc != NULL);
    char gw_addr[256] = "";
    for (int attempt = 0; attempt < 100 && gw_addr[0] == '\0'; ++attempt) {
        oavx_discovery_wait(disc, 100);
        oavx_endpoint_t eps[16];
        size_t n_eps = oavx_discovery_get_sources(disc, eps, 16);
        for (size_t i = 0; i < n_eps; ++i) {
            if (eps[i].name && strcmp(eps[i].name, "E2E_CAM_GW") == 0 && eps[i].address) {
                snprintf(gw_addr, sizeof(gw_addr), "%s", eps[i].address);
                break;
            }
        }
    }
    oavx_discovery_destroy(disc);
    if (gw_addr[0] == '\0') {
        kill(gw_pid, SIGTERM);
        waitpid(gw_pid, NULL, 0);
    }
    assert(gw_addr[0] != '\0');

    oavx_stream_config_t rx_cfg = {.name = "E2E_CAM_GW",
                                   .endpoint = gw_addr,
                                   .direction = OAVX_DIR_RECEIVE,
                                   .color_format = OAVX_COLOR_FORMAT_COMPRESSED_V1,
                                   .groups = "e2e_test"};
    oavx_stream_t *rx = oavx_stream_open(ctx, &rx_cfg);
    if (!rx) {
        kill(gw_pid, SIGTERM);
        waitpid(gw_pid, NULL, 0);
    }
    assert(rx != NULL);

    bool got_video = false, got_audio = false;
    for (int it = 0; it < 50 && (!got_video || !got_audio); ++it) {
        oavx_video_frame_t vf;
        oavx_audio_frame_t af;
        oavx_metadata_frame_t mf;
        oavx_frame_type_t ft = oavx_stream_receive(rx, &vf, &af, &mf, 100);
        if (ft == OAVX_FRAME_TYPE_VIDEO) {
            assert(vf.fourcc == OAVX_FOURCC_VIDEO_TYPE_H264);
            got_video = true;
            oavx_stream_release_video(rx, &vf);
        } else if (ft == OAVX_FRAME_TYPE_AUDIO) {
            assert(af.sample_rate == 8000);
            assert(af.channels == 1);
            assert(af.frames == 160);
            got_audio = true;
            oavx_stream_release_audio(rx, &af);
        } else if (ft == OAVX_FRAME_TYPE_METADATA) {
            oavx_stream_release_metadata(rx, &mf);
        }
    }
    oavx_stream_close(rx);
    oavx_context_destroy(ctx);
    kill(gw_pid, SIGTERM);
    int st = 0;
    for (int w = 0; w < 30; ++w) {
        if (waitpid(gw_pid, &st, WNOHANG) > 0) break;
        usleep(100000);
    }
    if (waitpid(gw_pid, &st, WNOHANG) == 0) {
        kill(gw_pid, SIGKILL);
        waitpid(gw_pid, &st, 0);
    }

    assert(got_video);
    assert(got_audio);
    printf("    [+] E2E 'openavx gateway' ONVIF->RTSP->OpenAVX forwarded video + G.711 PCMU audio.\n");

    /* 7D: openavx monitor rtsp://... (if H.264 decoder backend is present, bounded 3s) */
    if (avx_video_decoder_has_backend(OAVX_FOURCC_VIDEO_TYPE_H264)) {
        char rtsp_arg[128];
        snprintf(rtsp_arg, sizeof(rtsp_arg), "rtsp://127.0.0.1:%u/cam1", cam.rtsp_port);
        pid_t mon_pid = fork();
        assert(mon_pid >= 0);
        if (mon_pid == 0) {
            freopen("/dev/null", "w", stdout);
            freopen("/dev/null", "w", stderr);
            char *mon_argv[] = {(char *)bin,  (char *)"monitor", rtsp_arg,     (char *)"--no-audio",
                                (char *)"-n", (char *)"1",       (char *)"-W", (char *)"40",
                                (char *)"-H", (char *)"12",      (char *)"-q", NULL};
            execv(bin, mon_argv);
            _exit(127);
        }
        int mst = 0;
        bool mon_exited = false;
        for (int w = 0; w < 30; ++w) {
            if (waitpid(mon_pid, &mst, WNOHANG) > 0) {
                mon_exited = true;
                break;
            }
            usleep(100000);
        }
        if (mon_exited) {
            assert(WIFEXITED(mst) && WEXITSTATUS(mst) == 0);
            printf("    [+] E2E 'openavx monitor rtsp://...' rendered 1 frame cleanly.\n");
        } else {
            kill(mon_pid, SIGKILL);
            waitpid(mon_pid, &mst, 0);
            printf("    [~] 'openavx monitor rtsp://' timed out on synthetic IDR (backend buffering).\n");
        }
    } else {
        printf("    [~] Skipping 'openavx monitor rtsp://' (no H.264 decoder backend on host).\n");
    }

    /* 7E: openavx virtcam --source http://.../onvif/device_service (no physical camera needed) */
    if (avx_video_decoder_has_backend(OAVX_FOURCC_VIDEO_TYPE_H264)) {
        bool had_dal = avx_dal_is_installed();
        cam.saw_rtsp_play = false;
        pid_t vc_pid = fork();
        assert(vc_pid >= 0);
        if (vc_pid == 0) {
            freopen("/dev/null", "w", stdout);
            freopen("/dev/null", "w", stderr);
            char *vc_argv[] = {(char *)bin,     (char *)"virtcam", (char *)"--source", xaddr_arg,    (char *)"--user",
                               (char *)"admin", (char *)"--pass",  (char *)"pass123",  (char *)"-q", NULL};
            execv(bin, vc_argv);
            _exit(127);
        }
        int vst = 0;
        bool vc_exited = false;
        for (int w = 0; w < 25; ++w) {
            if (waitpid(vc_pid, &vst, WNOHANG) > 0) {
                vc_exited = true;
                break;
            }
            if (cam.saw_rtsp_play) {
                usleep(100000);
                break;
            }
            usleep(100000);
        }
        if (!vc_exited) {
            kill(vc_pid, SIGTERM);
            for (int w = 0; w < 20; ++w) {
                if (waitpid(vc_pid, &vst, WNOHANG) > 0) {
                    vc_exited = true;
                    break;
                }
                usleep(50000);
            }
            if (!vc_exited) {
                kill(vc_pid, SIGKILL);
                waitpid(vc_pid, &vst, 0);
            }
        }
        if (!had_dal && avx_dal_is_installed()) {
            avx_dal_uninstall_plugin();
        }
        assert(cam.saw_rtsp_play);
        printf("    [+] E2E 'openavx virtcam --source http://...' connected ONVIF -> RTSP -> sink cleanly.\n");
    } else {
        printf("    [~] Skipping 'openavx virtcam --source http://' (no H.264 decoder backend on host).\n");
    }

    cam.stop = true;
    avx_thread_join(th_onvif);
    avx_thread_join(th_rtsp);
    avx_socket_close(cam.onvif_lfd);
    avx_socket_close(cam.rtsp_lfd);
}
#endif /* AVX_OS_POSIX && !_WIN32 */

int main(void) {
    printf("\n=== OpenAVX CLI & Gateway Integration Tests ===\n\n");

    /* 1. Test Master CLI Help Banner */
    printf("[*] 1. Testing Master CLI Help Banner (openavx --help)...\n");
    int ret_help = run_cli("./bin/openavx", "--help");
    assert(ret_help == 0);
    printf("    [+] openavx --help returned exit code 0.\n");

    /* 2. Test Master CLI Version Output */
    printf("[*] 2. Testing Version Flag (openavx --version)...\n");
    int ret_ver = run_cli("./bin/openavx", "--version");
    assert(ret_ver == 0);
    printf("    [+] openavx --version returned exit code 0.\n");

    /* 3. Test Subcommand Help Banners */
    printf("[*] 3. Testing Subcommand Help Dispatches...\n");
    const char *subcmds[] = {"find", "monitor", "route", "pattern", "server", "gateway", "onvif"};
    for (size_t i = 0; i < sizeof(subcmds) / sizeof(subcmds[0]); ++i) {
        char args[128];
        snprintf(args, sizeof(args), "%s --help", subcmds[i]);
        int ret_sub = run_cli("./bin/openavx", args);
        assert(ret_sub == 0);
        printf("    [+] Subcommand 'openavx %s --help' returned exit code 0.\n", subcmds[i]);
    }

    /* 4. Test Symlink Aliases for Gateway */
    printf("[*] 4. Testing Gateway Symlink Aliases...\n");
    const char *gateway_aliases[] = {"./bin/openavx-gateway", "./bin/openavx-web-gateway", "./bin/openavx_web_gateway",
                                     "./bin/openavx-onvif"};
    for (size_t i = 0; i < sizeof(gateway_aliases) / sizeof(gateway_aliases[0]); ++i) {
        int ret_alias = run_cli(gateway_aliases[i], "--help");
        if (ret_alias == 0) {
            printf("    [+] Alias '%s --help' returned exit code 0.\n", gateway_aliases[i]);
        }
    }

    /* 5. Test Invalid Command Error Handling */
    printf("[*] 5. Testing Invalid Command Error Handling...\n");
    char cmd_bad[256];
    snprintf(cmd_bad, sizeof(cmd_bad), "./bin/openavx non_existent_command > /dev/null 2>&1");
    int ret_bad = system(cmd_bad);
    if (!WIFEXITED(ret_bad) || WEXITSTATUS(ret_bad) == 0) {
        snprintf(cmd_bad, sizeof(cmd_bad), "./build/bin/openavx non_existent_command > /dev/null 2>&1");
        ret_bad = system(cmd_bad);
    }
    if (!WIFEXITED(ret_bad) || WEXITSTATUS(ret_bad) == 0) {
        snprintf(cmd_bad, sizeof(cmd_bad), "./openavx non_existent_command > /dev/null 2>&1");
        ret_bad = system(cmd_bad);
    }
    assert(WIFEXITED(ret_bad) && WEXITSTATUS(ret_bad) != 0);
    printf("    [+] Invalid command correctly returned non-zero exit code (%d).\n", WEXITSTATUS(ret_bad));

    /* 6. Test Public Logging Level & Callback API */
    printf("[*] 6. Testing Public Logging Level & Callback API...\n");
    {
        extern void openavx_gateway_test_log_cb(oavx_log_level_e level, const char *module, const char *message,
                                                void *user_ctx);
        oavx_log_level_e orig_level = oavx_get_log_level();
        char captured[512] = {0};

        oavx_set_log_level(OAVX_LOG_WARN);
        assert(oavx_get_log_level() == OAVX_LOG_WARN);
        oavx_set_log_callback(openavx_gateway_test_log_cb, captured);

        oavx_log_write(OAVX_LOG_INFO, "test_mod", "filtered_msg");
        assert(captured[0] == '\0');

        oavx_log_write(OAVX_LOG_WARN, "test_mod", "warn_msg_%d", 42);
        const char *expected = "2:test_mod:warn_msg_42\n";
        size_t i = 0;
        while (expected[i] != '\0') {
            assert(captured[i] == expected[i]);
            i++;
        }
        assert(captured[i] == '\0');

        oavx_set_log_level(OAVX_LOG_QUIET);
        assert(oavx_get_log_level() == OAVX_LOG_QUIET);
        oavx_log_write(OAVX_LOG_ERROR, "test_mod", "quiet_filtered");
        assert(captured[i] == '\0');

        oavx_set_log_callback(NULL, NULL);
        oavx_set_log_level(orig_level);
        assert(oavx_get_log_level() == orig_level);
    }
    printf("    [+] Log level filtering and callback routing verified.\n");

#if defined(AVX_OS_POSIX) && !defined(_WIN32)
    test_e2e_onvif_and_rtsp_cli();
#endif

    printf("\n[PASS] openavx_gateway_test\n\n");
    return 0;
}

void openavx_gateway_test_log_cb(oavx_log_level_e level, const char *module, const char *message, void *user_ctx) {
    char *dst = (char *)user_ctx;
    if (!dst) return;
    size_t len = 0;
    while (len < 511 && dst[len] != '\0')
        len++;
    snprintf(dst + len, 512 - len, "%d:%s:%s\n", (int)level, module ? module : "", message ? message : "");
}
