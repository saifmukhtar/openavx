/*
 * SPDX-License-Identifier: AGPL-3.0-or-later WITH Classpath-exception-2.0
 * Copyright (c) 2026 Saif Mukhtar
 *
 * OpenAVX - Open Audio-Video eXchange
 * test/openavx_onvif_test.c - ONVIF WS-Discovery, Stream URI & PTZ Control Tests
 */

#define _GNU_SOURCE
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "avx_onvif.h"
#include "avx_platform.h"
#include "openavx.h"

typedef struct {
    avx_socket_t udp_fd;
    uint16_t udp_port;
    bool saw_probe;
} mock_wsd_t;

static void *mock_wsd_thread(void *arg) {
    mock_wsd_t *m = (mock_wsd_t *)arg;
    avx_pollfd_t pfd = {m->udp_fd, POLLIN, 0};
    if (avx_poll(&pfd, 1, 1500) <= 0) return NULL;

    char rx[2048];
    struct sockaddr_in src;
    avx_socklen_t slen = sizeof(src);
    ssize_t n = recvfrom(m->udp_fd, rx, sizeof(rx) - 1, 0, (struct sockaddr *)&src, &slen);
    if (n <= 0) return NULL;
    rx[n] = '\0';
    if (strstr(rx, "NetworkVideoTransmitter") != NULL) {
        m->saw_probe = true;
    }

    const char *match =
        "<?xml version=\"1.0\" encoding=\"utf-8\"?>"
        "<e:Envelope xmlns:e=\"http://www.w3.org/2003/05/soap-envelope\" "
        "xmlns:d=\"http://schemas.xmlsoap.org/ws/2005/04/discovery\">"
        "<e:Body><d:ProbeMatches><d:ProbeMatch>"
        "<d:Scopes>onvif://www.onvif.org/name/StudioCam1 onvif://www.onvif.org/hardware/PTZ-4K</d:Scopes>"
        "<d:XAddrs>http://127.0.0.1:8080/onvif/device_service</d:XAddrs>"
        "</d:ProbeMatch></d:ProbeMatches></e:Body></e:Envelope>";
    /* Send twice to test deduplication */
    sendto(m->udp_fd, match, (int)strlen(match), 0, (struct sockaddr *)&src, slen);
    sendto(m->udp_fd, match, (int)strlen(match), 0, (struct sockaddr *)&src, slen);
    return NULL;
}

typedef struct {
    avx_socket_t lfd;
    uint16_t port;
    bool saw_wsse;
    bool saw_skewed_created;
    bool saw_http_digest;
    bool saw_cont_move;
    bool saw_abs_move;
    bool saw_stop;
    bool saw_preset;
} mock_onvif_http_t;

static void *mock_onvif_http_thread(void *arg) {
    mock_onvif_http_t *m = (mock_onvif_http_t *)arg;
    for (int req_i = 0; req_i < 16; ++req_i) {
        avx_pollfd_t lpfd = {m->lfd, POLLIN, 0};
        if (avx_poll(&lpfd, 1, 1500) <= 0) break;
        struct sockaddr_in sa;
        avx_socklen_t sl = sizeof(sa);
        avx_socket_t cfd = accept(m->lfd, (struct sockaddr *)&sa, &sl);
        if (!avx_socket_is_valid(cfd)) break;

        char buf[8192];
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

        if (strstr(buf, "PasswordDigest") != NULL && strstr(buf, "<Username>admin</Username>") != NULL) {
            m->saw_wsse = true;
            if (strstr(buf, "2030-01-01T12:00:") != NULL) {
                m->saw_skewed_created = true;
            }
        }

        char body[2048];
        if (strstr(buf, "GetSystemDateAndTime") != NULL) {
            snprintf(body, sizeof(body),
                     "<s:Envelope xmlns:s=\"http://www.w3.org/2003/05/soap-envelope\" "
                     "xmlns:tds=\"http://www.onvif.org/ver10/device/wsdl\" "
                     "xmlns:tt=\"http://www.onvif.org/ver10/schema\">"
                     "<s:Body><tds:GetSystemDateAndTimeResponse><tds:SystemDateAndTime>"
                     "<tt:UTCDateTime>"
                     "<tt:Time><tt:Hour>12</tt:Hour><tt:Minute>0</tt:Minute><tt:Second>0</tt:Second></tt:Time>"
                     "<tt:Date><tt:Year>2030</tt:Year><tt:Month>1</tt:Month><tt:Day>1</tt:Day></tt:Date>"
                     "</tt:UTCDateTime>"
                     "</tds:SystemDateAndTime></tds:GetSystemDateAndTimeResponse></s:Body></s:Envelope>");
        } else if (strstr(buf, "GetCapabilities") != NULL) {
            snprintf(body, sizeof(body),
                     "<s:Envelope xmlns:s=\"http://www.w3.org/2003/05/soap-envelope\" "
                     "xmlns:tt=\"http://www.onvif.org/ver10/schema\">"
                     "<s:Body><tds:GetCapabilitiesResponse><tds:Capabilities>"
                     "<tt:Media><tt:XAddr>http://127.0.0.1:%u/onvif/media_service</tt:XAddr></tt:Media>"
                     "<tt:PTZ><tt:XAddr>http://127.0.0.1:%u/onvif/ptz_service</tt:XAddr></tt:PTZ>"
                     "</tds:Capabilities></tds:GetCapabilitiesResponse></s:Body></s:Envelope>",
                     m->port, m->port);
        } else if (strstr(buf, "GetProfiles") != NULL) {
            if (!strstr(buf, "Authorization: Digest")) {
                const char *unauth =
                    "HTTP/1.1 401 Unauthorized\r\n"
                    "WWW-Authenticate: Digest realm=\"ONVIF\", nonce=\"1234567890abcdef\", qop=\"auth\"\r\n"
                    "Content-Length: 0\r\nConnection: close\r\n\r\n";
                send(cfd, unauth, (int)strlen(unauth), 0);
                avx_socket_close(cfd);
                continue;
            }
            if (strstr(buf, "username=\"admin\"") != NULL) {
                m->saw_http_digest = true;
            }
            snprintf(body, sizeof(body),
                     "<s:Envelope xmlns:s=\"http://www.w3.org/2003/05/soap-envelope\" "
                     "xmlns:trt=\"http://www.onvif.org/ver10/media/wsdl\">"
                     "<s:Body><trt:GetProfilesResponse>"
                     "<trt:Profiles token=\"MainProfile\"/>"
                     "<trt:Profiles token=\"SubProfile\"/>"
                     "</trt:GetProfilesResponse></s:Body></s:Envelope>");
        } else if (strstr(buf, "GetStreamUri") != NULL) {
            const char *uri = (strstr(buf, "SubProfile") != NULL) ? "rtsp://127.0.0.1:554/stream?ch=1&amp;sub=1"
                                                                  : "rtsp://127.0.0.1:554/stream?ch=1&amp;sub=0";
            snprintf(body, sizeof(body),
                     "<s:Envelope xmlns:s=\"http://www.w3.org/2003/05/soap-envelope\" "
                     "xmlns:tt=\"http://www.onvif.org/ver10/schema\">"
                     "<s:Body><trt:GetStreamUriResponse><trt:MediaUri>"
                     "<tt:Uri>%s</tt:Uri>"
                     "</trt:MediaUri></trt:GetStreamUriResponse></s:Body></s:Envelope>",
                     uri);
        } else if (strstr(buf, "ContinuousMove") != NULL) {
            if (strstr(buf, "x=\"1.000\"") && strstr(buf, "y=\"-0.500\"")) m->saw_cont_move = true;
            snprintf(body, sizeof(body), "<s:Envelope><s:Body><tptz:ContinuousMoveResponse/></s:Body></s:Envelope>");
        } else if (strstr(buf, "AbsoluteMove") != NULL) {
            if (strstr(buf, "x=\"0.250\"") && strstr(buf, "y=\"-0.250\"")) m->saw_abs_move = true;
            snprintf(body, sizeof(body), "<s:Envelope><s:Body><tptz:AbsoluteMoveResponse/></s:Body></s:Envelope>");
        } else if (strstr(buf, ":Stop>") != NULL) {
            if (strstr(buf, "<tptz:PanTilt>true</tptz:PanTilt>")) m->saw_stop = true;
            snprintf(body, sizeof(body), "<s:Envelope><s:Body><tptz:StopResponse/></s:Body></s:Envelope>");
        } else if (strstr(buf, "GotoPreset") != NULL) {
            if (strstr(buf, "<tptz:PresetToken>3</tptz:PresetToken>")) m->saw_preset = true;
            snprintf(body, sizeof(body), "<s:Envelope><s:Body><tptz:GotoPresetResponse/></s:Body></s:Envelope>");
        } else {
            avx_socket_close(cfd);
            continue;
        }

        char resp[4096];
        snprintf(resp, sizeof(resp),
                 "HTTP/1.1 200 OK\r\nContent-Type: application/soap+xml\r\n"
                 "Content-Length: %zu\r\nConnection: close\r\n\r\n%s",
                 strlen(body), body);
        send(cfd, resp, (int)strlen(resp), 0);
        avx_socket_close(cfd);
    }
    return NULL;
}

static void test_ws_discovery(void) {
    printf("[*] Test 1: ONVIF WS-Discovery Probe/ProbeMatch & Deduplication...\n");
    avx_socket_t ufd = socket(AF_INET, SOCK_DGRAM, 0);
    assert(avx_socket_is_valid(ufd));
    struct sockaddr_in usa;
    memset(&usa, 0, sizeof(usa));
    usa.sin_family = AF_INET;
    usa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    usa.sin_port = 0;
    assert(bind(ufd, (struct sockaddr *)&usa, sizeof(usa)) == 0);
    avx_socklen_t sl = sizeof(usa);
    assert(getsockname(ufd, (struct sockaddr *)&usa, &sl) == 0);

    mock_wsd_t m = {.udp_fd = ufd, .udp_port = ntohs(usa.sin_port)};
    avx_thread_t th;
    assert(avx_thread_create(&th, mock_wsd_thread, &m) == 0);

    avx_onvif_device_t devs[4];
    int n = avx_onvif_discover_to("127.0.0.1", m.udp_port, devs, 4, 400);
    avx_thread_join(th);
    avx_socket_close(ufd);

    assert(m.saw_probe);
    assert(n == 1);
    assert(strcmp(devs[0].xaddr, "http://127.0.0.1:8080/onvif/device_service") == 0);
    assert(strcmp(devs[0].name, "StudioCam1") == 0);
    assert(strcmp(devs[0].hardware, "PTZ-4K") == 0);
    printf("    [PASS] Test 1 passed.\n");
}

static void test_onvif_stream_uri_and_ptz(void) {
    printf("[*] Test 2: ONVIF GetCapabilities -> GetProfiles -> GetStreamUri & PTZ...\n");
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
    assert(listen(lfd, 16) == 0);
    avx_socklen_t sl = sizeof(lsa);
    assert(getsockname(lfd, (struct sockaddr *)&lsa, &sl) == 0);
    uint16_t port = ntohs(lsa.sin_port);

    mock_onvif_http_t m = {.lfd = lfd, .port = port};
    avx_thread_t th;
    assert(avx_thread_create(&th, mock_onvif_http_thread, &m) == 0);

    char xaddr[128];
    snprintf(xaddr, sizeof(xaddr), "http://127.0.0.1:%u/onvif/device_service", port);

    avx_onvif_media_info_t info;
    assert(avx_onvif_get_stream_uri(xaddr, "admin", "pass123", 0, &info, 1500) == 0);
    assert(info.has_ptz);
    assert(strcmp(info.profile_token, "MainProfile") == 0);
    assert(strcmp(info.rtsp_uri, "rtsp://admin:pass123@127.0.0.1:554/stream?ch=1&sub=0") == 0);

    assert(avx_onvif_ptz_continuous_move(info.ptz_xaddr, info.profile_token, "admin", "pass123", 1.5f, -0.5f, 0.2f,
                                         1500) == 0);
    assert(avx_onvif_ptz_absolute_move(info.ptz_xaddr, info.profile_token, "admin", "pass123", 0.25f, -0.25f, 0.5f,
                                       1500) == 0);
    assert(avx_onvif_ptz_stop(info.ptz_xaddr, info.profile_token, "admin", "pass123", true, true, 1500) == 0);
    assert(avx_onvif_ptz_goto_preset(info.ptz_xaddr, info.profile_token, "admin", "pass123", "3", 1500) == 0);

    avx_thread_join(th);
    avx_socket_close(lfd);

    assert(m.saw_wsse);
    assert(m.saw_skewed_created);
    assert(m.saw_http_digest);
    assert(m.saw_cont_move);
    assert(m.saw_abs_move);
    assert(m.saw_stop);
    assert(m.saw_preset);
    printf("    [PASS] Test 2 passed.\n");
}

typedef struct {
    avx_socket_t lfd;
    uint16_t port;
    bool saw_get_services;
    bool saw_tr2_profiles;
    bool saw_tr2_stream_uri;
} mock_media2_http_t;

static void *mock_media2_http_thread(void *arg) {
    mock_media2_http_t *m = (mock_media2_http_t *)arg;
    for (int req_i = 0; req_i < 8; ++req_i) {
        avx_pollfd_t lpfd = {m->lfd, POLLIN, 0};
        if (avx_poll(&lpfd, 1, 1500) <= 0) break;
        struct sockaddr_in sa;
        avx_socklen_t sl = sizeof(sa);
        avx_socket_t cfd = accept(m->lfd, (struct sockaddr *)&sa, &sl);
        if (!avx_socket_is_valid(cfd)) break;

        char buf[8192];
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

        char body[2048];
        if (strstr(buf, "GetSystemDateAndTime") != NULL) {
            snprintf(body, sizeof(body),
                     "<s:Envelope><s:Body><tds:GetSystemDateAndTimeResponse/></s:Body></s:Envelope>");
        } else if (strstr(buf, "GetCapabilities") != NULL) {
            snprintf(body, sizeof(body),
                     "<s:Envelope><s:Body><tds:GetCapabilitiesResponse><tds:Capabilities>"
                     "<tt:Media><tt:XAddr>http://127.0.0.1:%u/onvif/media_service</tt:XAddr></tt:Media>"
                     "</tds:Capabilities></tds:GetCapabilitiesResponse></s:Body></s:Envelope>",
                     m->port);
        } else if (strstr(buf, "trt:GetProfiles") != NULL) {
            /* Media1 returns no profiles, forcing Media2 fallback */
            snprintf(body, sizeof(body), "<s:Envelope><s:Body><trt:GetProfilesResponse/></s:Body></s:Envelope>");
        } else if (strstr(buf, "GetServices") != NULL) {
            m->saw_get_services = true;
            snprintf(body, sizeof(body),
                     "<s:Envelope><s:Body><tds:GetServicesResponse>"
                     "<tds:Service><tds:Namespace>http://www.onvif.org/ver20/media/wsdl</tds:Namespace>"
                     "<tds:XAddr>http://127.0.0.1:%u/onvif/media2_service</tds:XAddr></tds:Service>"
                     "</tds:GetServicesResponse></s:Body></s:Envelope>",
                     m->port);
        } else if (strstr(buf, "tr2:GetProfiles") != NULL) {
            m->saw_tr2_profiles = true;
            snprintf(body, sizeof(body),
                     "<s:Envelope><s:Body><tr2:GetProfilesResponse>"
                     "<tr2:Profiles token=\"H265_Main\"/>"
                     "</tr2:GetProfilesResponse></s:Body></s:Envelope>");
        } else if (strstr(buf, "tr2:GetStreamUri") != NULL) {
            if (strstr(buf, "<tr2:Protocol>RTSP</tr2:Protocol>") != NULL &&
                strstr(buf, "<tr2:ProfileToken>H265_Main</tr2:ProfileToken>") != NULL) {
                m->saw_tr2_stream_uri = true;
            }
            snprintf(body, sizeof(body),
                     "<s:Envelope><s:Body><tr2:GetStreamUriResponse>"
                     "<tr2:Uri>rtsp://127.0.0.1:554/h265/main</tr2:Uri>"
                     "</tr2:GetStreamUriResponse></s:Body></s:Envelope>");
        } else {
            avx_socket_close(cfd);
            continue;
        }

        char resp[4096];
        snprintf(resp, sizeof(resp),
                 "HTTP/1.1 200 OK\r\nContent-Type: application/soap+xml\r\n"
                 "Content-Length: %zu\r\nConnection: close\r\n\r\n%s",
                 strlen(body), body);
        send(cfd, resp, (int)strlen(resp), 0);
        avx_socket_close(cfd);
    }
    return NULL;
}

static void test_onvif_media2_fallback(void) {
    printf("[*] Test 3: ONVIF Media2 (ver20/media/wsdl) Fallback...\n");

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
    assert(listen(lfd, 16) == 0);
    avx_socklen_t sl = sizeof(lsa);
    assert(getsockname(lfd, (struct sockaddr *)&lsa, &sl) == 0);
    uint16_t port = ntohs(lsa.sin_port);

    mock_media2_http_t m = {.lfd = lfd, .port = port};
    avx_thread_t th;
    assert(avx_thread_create(&th, mock_media2_http_thread, &m) == 0);

    char xaddr[128];
    snprintf(xaddr, sizeof(xaddr), "http://127.0.0.1:%u/onvif/device_service", port);

    avx_onvif_media_info_t info;
    assert(avx_onvif_get_stream_uri(xaddr, "admin", "pass123", 0, &info, 1500) == 0);
    assert(strcmp(info.profile_token, "H265_Main") == 0);
    assert(strcmp(info.rtsp_uri, "rtsp://admin:pass123@127.0.0.1:554/h265/main") == 0);

    avx_thread_join(th);
    avx_socket_close(lfd);

    assert(m.saw_get_services);
    assert(m.saw_tr2_profiles);
    assert(m.saw_tr2_stream_uri);
    printf("    [PASS] Test 3 passed.\n");
}

int main(void) {
    oavx_context_t *ctx = oavx_context_create();
    assert(ctx != NULL);
    test_ws_discovery();
    test_onvif_stream_uri_and_ptz();
    test_onvif_media2_fallback();
    oavx_context_destroy(ctx);
    printf("[*] All ONVIF tests passed.\n");
    return 0;
}
