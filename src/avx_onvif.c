/*
 * SPDX-License-Identifier: AGPL-3.0-or-later WITH Classpath-exception-2.0
 * Copyright (c) 2026 Saif Mukhtar
 *
 * OpenAVX - Open Audio-Video eXchange
 * src/avx_onvif.c - ONVIF Profile S/T Discovery, Stream URI & PTZ Control
 */

#define _POSIX_C_SOURCE 200809L
#define _GNU_SOURCE

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "avx_crypto.h"
#include "avx_internal.h"
#include "avx_onvif.h"
#include "avx_platform.h"
#include "avx_rtsp.h"

#define ONVIF_WS_DISCOVERY_IP "239.255.255.250"
#define ONVIF_WS_DISCOVERY_PORT 3702

static inline uint32_t sha1_rol(uint32_t v, int bits) {
    return (v << bits) | (v >> (32 - bits));
}

static void onvif_sha1(const uint8_t *data, size_t len, uint8_t out[20]) {
    size_t padded_len = ((len + 8) / 64 + 1) * 64;
    uint8_t *msg = (uint8_t *)calloc(1, padded_len);
    if (!msg) {
        memset(out, 0, 20);
        return;
    }
    if (len > 0) memcpy(msg, data, len);
    msg[len] = 0x80;
    uint64_t bits = (uint64_t)len * 8ULL;
    for (int i = 0; i < 8; ++i) {
        msg[padded_len - 1 - i] = (uint8_t)((bits >> (8 * i)) & 0xFFu);
    }

    uint32_t h0 = 0x67452301u, h1 = 0xEFCDAB89u, h2 = 0x98BADCFEu, h3 = 0x10325476u, h4 = 0xC3D2E1F0u;
    for (size_t off = 0; off < padded_len; off += 64) {
        uint32_t w[80];
        for (int i = 0; i < 16; ++i) {
            const uint8_t *p = msg + off + i * 4;
            w[i] = ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3];
        }
        for (int i = 16; i < 80; ++i) {
            w[i] = sha1_rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
        }
        uint32_t a = h0, b = h1, c = h2, d = h3, e = h4;
        for (int i = 0; i < 80; ++i) {
            uint32_t f, k;
            if (i < 20) {
                f = (b & c) | ((~b) & d);
                k = 0x5A827999u;
            } else if (i < 40) {
                f = b ^ c ^ d;
                k = 0x6ED9EBA1u;
            } else if (i < 60) {
                f = (b & c) | (b & d) | (c & d);
                k = 0x8F1BBCDCu;
            } else {
                f = b ^ c ^ d;
                k = 0xCA62C1D6u;
            }
            uint32_t temp = sha1_rol(a, 5) + f + e + k + w[i];
            e = d;
            d = c;
            c = sha1_rol(b, 30);
            b = a;
            a = temp;
        }
        h0 += a;
        h1 += b;
        h2 += c;
        h3 += d;
        h4 += e;
    }
    free(msg);
    uint32_t h[5] = {h0, h1, h2, h3, h4};
    for (int i = 0; i < 5; ++i) {
        out[i * 4 + 0] = (uint8_t)((h[i] >> 24) & 0xFFu);
        out[i * 4 + 1] = (uint8_t)((h[i] >> 16) & 0xFFu);
        out[i * 4 + 2] = (uint8_t)((h[i] >> 8) & 0xFFu);
        out[i * 4 + 3] = (uint8_t)(h[i] & 0xFFu);
    }
}

static void onvif_unescape_xml(char *s) {
    char *r = s, *w = s;
    while (*r) {
        if (strncmp(r, "&amp;", 5) == 0) {
            *w++ = '&';
            r += 5;
        } else if (strncmp(r, "&lt;", 4) == 0) {
            *w++ = '<';
            r += 4;
        } else if (strncmp(r, "&gt;", 4) == 0) {
            *w++ = '>';
            r += 4;
        } else if (strncmp(r, "&quot;", 6) == 0) {
            *w++ = '"';
            r += 6;
        } else {
            *w++ = *r++;
        }
    }
    *w = '\0';
}

/* Finds <ns:tag ...>value</ns:tag> or <tag ...>value</tag> inside xml_start..xml_end */
static bool onvif_xml_extract_tag(const char *xml_start, const char *xml_end, const char *tag, char *out,
                                  size_t out_sz) {
    if (!xml_start || !tag || !out || out_sz == 0) return false;
    out[0] = '\0';
    size_t tlen = strlen(tag);
    const char *cur = xml_start;
    const char *limit = xml_end ? xml_end : (xml_start + strlen(xml_start));

    while (cur < limit) {
        const char *lt = (const char *)memchr(cur, '<', (size_t)(limit - cur));
        if (!lt) break;
        const char *gt = (const char *)memchr(lt + 1, '>', (size_t)(limit - (lt + 1)));
        if (!gt) break;

        if (lt[1] != '/' && lt[1] != '?' && lt[1] != '!') {
            const char *name_start = lt + 1;
            const char *name_end = name_start;
            while (name_end < gt && *name_end != ' ' && *name_end != '\t' && *name_end != '\r' && *name_end != '\n' &&
                   *name_end != '/') {
                name_end++;
            }
            const char *colon = (const char *)memchr(name_start, ':', (size_t)(name_end - name_start));
            const char *local = colon ? (colon + 1) : name_start;
            if ((size_t)(name_end - local) == tlen && memcmp(local, tag, tlen) == 0 && gt[-1] != '/') {
                const char *val_start = gt + 1;
                /* Find matching closing tag */
                const char *close_search = val_start;
                while (close_search < limit) {
                    const char *clt = strstr(close_search, "</");
                    if (!clt || clt >= limit) break;
                    const char *cgt = (const char *)memchr(clt + 2, '>', (size_t)(limit - (clt + 2)));
                    if (!cgt) break;
                    const char *cname = clt + 2;
                    const char *ccolon = (const char *)memchr(cname, ':', (size_t)(cgt - cname));
                    const char *clocal = ccolon ? (ccolon + 1) : cname;
                    if ((size_t)(cgt - clocal) == tlen && memcmp(clocal, tag, tlen) == 0) {
                        size_t vlen = (size_t)(clt - val_start);
                        while (vlen > 0 && isspace((unsigned char)val_start[0])) {
                            val_start++;
                            vlen--;
                        }
                        while (vlen > 0 && isspace((unsigned char)val_start[vlen - 1])) {
                            vlen--;
                        }
                        if (vlen >= out_sz) vlen = out_sz - 1;
                        memcpy(out, val_start, vlen);
                        out[vlen] = '\0';
                        onvif_unescape_xml(out);
                        return true;
                    }
                    close_search = cgt + 1;
                }
            }
        }
        cur = gt + 1;
    }
    return false;
}

static bool onvif_xml_extract_nth_profile_token(const char *xml, int index, char *out, size_t out_sz) {
    if (!xml || index < 0 || !out || out_sz == 0) return false;
    out[0] = '\0';
    int found = 0;
    const char *cur = xml;
    while (*cur) {
        const char *p = strstr(cur, "Profiles");
        if (!p) break;
        if (p > xml && (p[-1] == '<' || p[-1] == ':')) {
            const char *gt = strchr(p, '>');
            if (gt) {
                const char *tok = strstr(p, "token=\"");
                if (tok && tok < gt) {
                    tok += 7;
                    const char *q = strchr(tok, '"');
                    if (q && q < gt) {
                        if (found == index) {
                            size_t len = (size_t)(q - tok);
                            if (len >= out_sz) len = out_sz - 1;
                            memcpy(out, tok, len);
                            out[len] = '\0';
                            return true;
                        }
                        found++;
                    }
                }
            }
        }
        cur = p + 8;
    }
    return false;
}

static void onvif_md5_hex(const uint8_t *data, size_t len, char out_hex[33]) {
    static const uint32_t K[64] = {
        0xd76aa478U, 0xe8c7b756U, 0x242070dbU, 0xc1bdceeeU, 0xf57c0fafU, 0x4787c62aU, 0xa8304613U, 0xfd469501U,
        0x698098d8U, 0x8b44f7afU, 0xffff5bb1U, 0x895cd7beU, 0x6b901122U, 0xfd987193U, 0xa679438eU, 0x49b40821U,
        0xf61e2562U, 0xc040b340U, 0x265e5a51U, 0xe9b6c7aaU, 0xd62f105dU, 0x02441453U, 0xd8a1e681U, 0xe7d3fbc8U,
        0x21e1cde6U, 0xc33707d6U, 0xf4d50d87U, 0x455a14edU, 0xa9e3e905U, 0xfcefa3f8U, 0x676f02d9U, 0x8d2a4c8aU,
        0xfffa3942U, 0x8771f681U, 0x6d9d6122U, 0xfde5380cU, 0xa4beea44U, 0x4bdecfa9U, 0xf6bb4b60U, 0xbebfbc70U,
        0x289b7ec6U, 0xeaa127faU, 0xd4ef3085U, 0x04881d05U, 0xd9d4d039U, 0xe6db99e5U, 0x1fa27cf8U, 0xc4ac5665U,
        0xf4292244U, 0x432aff97U, 0xab9423a7U, 0xfc93a039U, 0x655b59c3U, 0x8f0ccc92U, 0xffeff47dU, 0x85845dd1U,
        0x6fa87e4fU, 0xfe2ce6e0U, 0xa3014314U, 0x4e0811a1U, 0xf7537e82U, 0xbd3af235U, 0x2ad7d2bbU, 0xeb86d391U};
    static const uint8_t S[64] = {7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22,
                                  5, 9,  14, 20, 5, 9,  14, 20, 5, 9,  14, 20, 5, 9,  14, 20,
                                  4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23,
                                  6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21};

    uint64_t bitlen = (uint64_t)len * 8ULL;
    size_t padded_len = ((len + 8) / 64 + 1) * 64;
    uint8_t *msg = (uint8_t *)calloc(1, padded_len);
    if (!msg) {
        out_hex[0] = '\0';
        return;
    }
    if (len > 0) memcpy(msg, data, len);
    msg[len] = 0x80;
    for (int i = 0; i < 8; i++) {
        msg[padded_len - 8 + i] = (uint8_t)((bitlen >> (i * 8)) & 0xFFU);
    }

    uint32_t a0 = 0x67452301U;
    uint32_t b0 = 0xefcdab89U;
    uint32_t c0 = 0x98badcfeU;
    uint32_t d0 = 0x10325476U;

    for (size_t off = 0; off < padded_len; off += 64) {
        uint32_t M[16];
        for (int i = 0; i < 16; i++) {
            size_t j = off + (size_t)i * 4;
            M[i] = (uint32_t)msg[j] | ((uint32_t)msg[j + 1] << 8) | ((uint32_t)msg[j + 2] << 16) |
                   ((uint32_t)msg[j + 3] << 24);
        }
        uint32_t A = a0, B = b0, C = c0, D = d0;
        for (int i = 0; i < 64; i++) {
            uint32_t F, g;
            if (i < 16) {
                F = (B & C) | ((~B) & D);
                g = (uint32_t)i;
            } else if (i < 32) {
                F = (D & B) | ((~D) & C);
                g = (uint32_t)((5 * i + 1) % 16);
            } else if (i < 48) {
                F = B ^ C ^ D;
                g = (uint32_t)((3 * i + 5) % 16);
            } else {
                F = C ^ (B | (~D));
                g = (uint32_t)((7 * i) % 16);
            }
            F += A + K[i] + M[g];
            A = D;
            D = C;
            C = B;
            B += (F << S[i]) | (F >> (32 - S[i]));
        }
        a0 += A;
        b0 += B;
        c0 += C;
        d0 += D;
    }
    free(msg);

    uint32_t st[4] = {a0, b0, c0, d0};
    static const char hex[] = "0123456789abcdef";
    for (int i = 0; i < 4; i++) {
        for (int b = 0; b < 4; b++) {
            uint8_t byte = (uint8_t)((st[i] >> (b * 8)) & 0xFFU);
            out_hex[(i * 4 + b) * 2] = hex[(byte >> 4) & 0xF];
            out_hex[(i * 4 + b) * 2 + 1] = hex[byte & 0xF];
        }
    }
    out_hex[32] = '\0';
}

static bool onvif_extract_auth_param(const char *hdr, const char *key, char *out, size_t out_sz) {
    out[0] = '\0';
    size_t klen = strlen(key);
    const char *p = hdr;
    while ((p = strstr(p, key)) != NULL) {
        if ((p == hdr || p[-1] == ' ' || p[-1] == ',' || p[-1] == '\t') && p[klen] == '=') {
            const char *v = p + klen + 1;
            if (*v == '"') {
                v++;
                const char *e = strchr(v, '"');
                if (!e) return false;
                size_t l = (size_t)(e - v);
                if (l >= out_sz) l = out_sz - 1;
                memcpy(out, v, l);
                out[l] = '\0';
                return true;
            } else {
                const char *e = v;
                while (*e && *e != ',' && *e != '\r' && *e != '\n' && *e != ' ')
                    e++;
                size_t l = (size_t)(e - v);
                if (l >= out_sz) l = out_sz - 1;
                memcpy(out, v, l);
                out[l] = '\0';
                return true;
            }
        }
        p += klen;
    }
    return false;
}

static void onvif_build_wsse_header(const char *user, const char *pass, int64_t time_offset_sec, char *out,
                                    size_t out_sz) {
    out[0] = '\0';
    if (!user || user[0] == '\0' || !pass) return;

    uint8_t nonce_raw[16];
    if (avx_crypto_random_bytes(nonce_raw, sizeof(nonce_raw)) != 0) {
        memset(nonce_raw, 0x42, sizeof(nonce_raw));
    }
    char nonce_b64[64];
    avx_base64_encode(nonce_raw, sizeof(nonce_raw), nonce_b64, sizeof(nonce_b64));

    time_t now = time(NULL) + (time_t)time_offset_sec;
    struct tm utc_tm;
#if defined(AVX_OS_WINDOWS)
    gmtime_s(&utc_tm, &now);
#else
    gmtime_r(&now, &utc_tm);
#endif
    char created[80];
    snprintf(created, sizeof(created), "%04d-%02d-%02dT%02d:%02d:%02dZ", utc_tm.tm_year + 1900, utc_tm.tm_mon + 1,
             utc_tm.tm_mday, utc_tm.tm_hour, utc_tm.tm_min, utc_tm.tm_sec);

    size_t clen = strlen(created);
    size_t plen = strlen(pass);
    size_t total = sizeof(nonce_raw) + clen + plen;
    uint8_t *buf = (uint8_t *)malloc(total);
    if (!buf) return;
    memcpy(buf, nonce_raw, sizeof(nonce_raw));
    memcpy(buf + sizeof(nonce_raw), created, clen);
    memcpy(buf + sizeof(nonce_raw) + clen, pass, plen);

    uint8_t sha1_dig[20];
    onvif_sha1(buf, total, sha1_dig);
    avx_crypto_secure_wipe(buf, total);
    free(buf);

    char dig_b64[64];
    avx_base64_encode(sha1_dig, sizeof(sha1_dig), dig_b64, sizeof(dig_b64));

    snprintf(out, out_sz,
             "<s:Header>"
             "<Security s:mustUnderstand=\"1\" "
             "xmlns=\"http://docs.oasis-open.org/wss/2004/01/oasis-200401-wss-wssecurity-secext-1.0.xsd\">"
             "<UsernameToken>"
             "<Username>%s</Username>"
             "<Password "
             "Type=\"http://docs.oasis-open.org/wss/2004/01/"
             "oasis-200401-wss-username-token-profile-1.0#PasswordDigest\">%s</Password>"
             "<Nonce "
             "EncodingType=\"http://docs.oasis-open.org/wss/2004/01/"
             "oasis-200401-wss-soap-message-security-1.0#Base64Binary\">%s</Nonce>"
             "<Created "
             "xmlns=\"http://docs.oasis-open.org/wss/2004/01/oasis-200401-wss-wssecurity-utility-1.0.xsd\">%s</Created>"
             "</UsernameToken>"
             "</Security>"
             "</s:Header>",
             user, dig_b64, nonce_b64, created);
}

static bool parse_http_url(const char *url, char *host, size_t host_sz, uint16_t *port, char *path, size_t path_sz) {
    if (!url || strncmp(url, "http://", 7) != 0) return false;
    const char *p = url + 7;
    const char *slash = strchr(p, '/');
    const char *auth_end = slash ? slash : (p + strlen(p));
    *port = 80;

    if (*p == '[') {
        const char *rbr = strchr(p + 1, ']');
        if (!rbr || rbr >= auth_end) return false;
        size_t hlen = (size_t)(rbr - (p + 1));
        if (hlen >= host_sz) hlen = host_sz - 1;
        memcpy(host, p + 1, hlen);
        host[hlen] = '\0';
        if (rbr + 1 < auth_end && rbr[1] == ':') *port = (uint16_t)atoi(rbr + 2);
    } else {
        const char *colon = strchr(p, ':');
        const char *hend = (colon && colon < auth_end) ? colon : auth_end;
        if (colon && colon < auth_end) *port = (uint16_t)atoi(colon + 1);
        size_t hlen = (size_t)(hend - p);
        if (hlen >= host_sz) hlen = host_sz - 1;
        memcpy(host, p, hlen);
        host[hlen] = '\0';
    }
    if (host[0] == '\0') return false;

    if (slash) {
        snprintf(path, path_sz, "%s", slash);
    } else {
        snprintf(path, path_sz, "/");
    }
    return true;
}

static int onvif_http_post_soap_once(const char *host, uint16_t port, const char *path, const char *auth_header,
                                     const char *soap_body, char *out_xml, size_t out_max, int timeout_ms,
                                     int *out_code) {
    if (out_code) *out_code = -1;
    avx_socket_t fd = avx_socket_connect_tcp(host, port);
    if (!avx_socket_is_valid(fd)) return -1;

    size_t blen = strlen(soap_body);
    char req[4608];
    int req_len;
    if (auth_header && auth_header[0] != '\0') {
        req_len = snprintf(req, sizeof(req),
                           "POST %s HTTP/1.1\r\n"
                           "Host: %s:%u\r\n"
                           "%s\r\n"
                           "Content-Type: application/soap+xml; charset=utf-8\r\n"
                           "Content-Length: %zu\r\n"
                           "Connection: close\r\n\r\n%s",
                           path, host, port, auth_header, blen, soap_body);
    } else {
        req_len = snprintf(req, sizeof(req),
                           "POST %s HTTP/1.1\r\n"
                           "Host: %s:%u\r\n"
                           "Content-Type: application/soap+xml; charset=utf-8\r\n"
                           "Content-Length: %zu\r\n"
                           "Connection: close\r\n\r\n%s",
                           path, host, port, blen, soap_body);
    }
    if (req_len <= 0 || (size_t)req_len >= sizeof(req)) {
        avx_socket_close(fd);
        return -1;
    }

    size_t sent = 0;
    while (sent < (size_t)req_len) {
        ssize_t n = send(fd, req + sent, (int)((size_t)req_len - sent), MSG_NOSIGNAL);
        if (n < 0) {
            int err = avx_socket_errno();
            if (err == EINTR) continue;
            if (err == AVX_EWOULDBLOCK || err == EAGAIN || err == EWOULDBLOCK) {
                avx_pollfd_t pfd = {fd, POLLOUT, 0};
                if (avx_poll(&pfd, 1, 1000) <= 0) {
                    avx_socket_close(fd);
                    return -1;
                }
                continue;
            }
            avx_socket_close(fd);
            return -1;
        }
        if (n == 0) {
            avx_socket_close(fd);
            return -1;
        }
        sent += (size_t)n;
    }

    size_t got = 0;
    int64_t deadline = avx_time_ms() + (timeout_ms > 0 ? timeout_ms : 2000);
    while (got < out_max - 1) {
        int rem = (int)(deadline - avx_time_ms());
        if (rem <= 0) break;
        avx_pollfd_t pfd = {fd, POLLIN, 0};
        int pr = avx_poll(&pfd, 1, rem);
        if (pr <= 0) break;
        ssize_t n = recv(fd, out_xml + got, (int)(out_max - 1 - got), 0);
        if (n < 0) {
            int err = avx_socket_errno();
            if (err == EINTR || err == AVX_EWOULDBLOCK || err == EAGAIN || err == EWOULDBLOCK) continue;
            break;
        }
        if (n == 0) break;
        got += (size_t)n;
    }
    out_xml[got] = '\0';
    avx_socket_close(fd);

    if (strncmp(out_xml, "HTTP/", 5) != 0) return -1;
    const char *sp = strchr(out_xml, ' ');
    if (!sp) return -1;
    int code = atoi(sp + 1);
    if (out_code) *out_code = code;
    if (code < 200 || code >= 300) return -1;
    return 0;
}

static int onvif_http_post_soap(const char *xaddr, const char *soap_body, const char *user, const char *pass,
                                char *out_xml, size_t out_max, int timeout_ms) {
    char host[128], path[256];
    uint16_t port = 80;
    if (!parse_http_url(xaddr, host, sizeof(host), &port, path, sizeof(path))) return -1;

    int code = -1;
    if (onvif_http_post_soap_once(host, port, path, NULL, soap_body, out_xml, out_max, timeout_ms, &code) == 0) {
        return 0;
    }
    if (code != 401 || !user || user[0] == '\0') return -1;

    const char *hdr_end = strstr(out_xml, "\r\n\r\n");
    size_t hdr_len = hdr_end ? (size_t)(hdr_end - out_xml) : strlen(out_xml);
    if (hdr_len >= 2048) hdr_len = 2047;
    char hdr[2048];
    memcpy(hdr, out_xml, hdr_len);
    hdr[hdr_len] = '\0';

    const char *www = strstr(hdr, "WWW-Authenticate:");
    if (!www) www = strstr(hdr, "www-authenticate:");
    if (!www) return -1;
    const char *dig = strstr(www, "Digest ");
    if (!dig) return -1;

    char realm[128], nonce[256], qop[64], opaque[128];
    if (!onvif_extract_auth_param(dig, "realm", realm, sizeof(realm)) ||
        !onvif_extract_auth_param(dig, "nonce", nonce, sizeof(nonce))) {
        return -1;
    }
    onvif_extract_auth_param(dig, "qop", qop, sizeof(qop));
    onvif_extract_auth_param(dig, "opaque", opaque, sizeof(opaque));

    char a1_in[512], ha1[33];
    snprintf(a1_in, sizeof(a1_in), "%s:%s:%s", user, realm, pass ? pass : "");
    onvif_md5_hex((const uint8_t *)a1_in, strlen(a1_in), ha1);

    char a2_in[384], ha2[33];
    snprintf(a2_in, sizeof(a2_in), "POST:%s", path);
    onvif_md5_hex((const uint8_t *)a2_in, strlen(a2_in), ha2);

    bool use_qop_auth = (strstr(qop, "auth") != NULL);
    const char *nc = "00000001";
    const char *cnonce = "0a4f113b";
    char resp_in[512], digest_resp[33];
    if (use_qop_auth) {
        snprintf(resp_in, sizeof(resp_in), "%s:%s:%s:%s:auth:%s", ha1, nonce, nc, cnonce, ha2);
    } else {
        snprintf(resp_in, sizeof(resp_in), "%s:%s:%s", ha1, nonce, ha2);
    }
    onvif_md5_hex((const uint8_t *)resp_in, strlen(resp_in), digest_resp);

    char auth_hdr[1024];
    int n = snprintf(auth_hdr, sizeof(auth_hdr),
                     "Authorization: Digest username=\"%s\", realm=\"%s\", nonce=\"%s\", uri=\"%s\", response=\"%s\"",
                     user, realm, nonce, path, digest_resp);
    if (n > 0 && (size_t)n < sizeof(auth_hdr) && use_qop_auth) {
        int m = snprintf(auth_hdr + n, sizeof(auth_hdr) - (size_t)n, ", qop=auth, nc=%s, cnonce=\"%s\"", nc, cnonce);
        if (m > 0) n += m;
    }
    if (n > 0 && (size_t)n < sizeof(auth_hdr) && opaque[0] != '\0') {
        snprintf(auth_hdr + n, sizeof(auth_hdr) - (size_t)n, ", opaque=\"%s\"", opaque);
    }

    return onvif_http_post_soap_once(host, port, path, auth_hdr, soap_body, out_xml, out_max, timeout_ms, NULL);
}

static int64_t onvif_civil_to_epoch(int y, int m, int d, int H, int M, int S) {
    y -= (m <= 2) ? 1 : 0;
    int64_t era = (y >= 0 ? y : y - 399) / 400;
    int64_t yoe = y - era * 400;
    int64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    int64_t days = era * 146097 + doe - 719468;
    return days * 86400 + (int64_t)H * 3600 + (int64_t)M * 60 + (int64_t)S;
}

static int64_t onvif_fetch_time_offset(const char *device_xaddr, int timeout_ms) {
    static const char *req_soap = "<s:Envelope xmlns:s=\"http://www.w3.org/2003/05/soap-envelope\" "
                                  "xmlns:tds=\"http://www.onvif.org/ver10/device/wsdl\">"
                                  "<s:Body><tds:GetSystemDateAndTime/></s:Body>"
                                  "</s:Envelope>";
    char resp[4096];
    if (onvif_http_post_soap(device_xaddr, req_soap, NULL, NULL, resp, sizeof(resp), timeout_ms) != 0) {
        return 0;
    }
    const char *utc_blk = strstr(resp, "UTCDateTime");
    if (!utc_blk) return 0;
    char sy[16], sm[16], sd[16], sH[16], sM[16], sS[16];
    if (!onvif_xml_extract_tag(utc_blk, NULL, "Year", sy, sizeof(sy)) ||
        !onvif_xml_extract_tag(utc_blk, NULL, "Month", sm, sizeof(sm)) ||
        !onvif_xml_extract_tag(utc_blk, NULL, "Day", sd, sizeof(sd)) ||
        !onvif_xml_extract_tag(utc_blk, NULL, "Hour", sH, sizeof(sH)) ||
        !onvif_xml_extract_tag(utc_blk, NULL, "Minute", sM, sizeof(sM)) ||
        !onvif_xml_extract_tag(utc_blk, NULL, "Second", sS, sizeof(sS))) {
        return 0;
    }
    int y = atoi(sy), m = atoi(sm), d = atoi(sd);
    int H = atoi(sH), M = atoi(sM), S = atoi(sS);
    if (y < 1970 || m < 1 || m > 12 || d < 1 || d > 31) return 0;
    int64_t cam_utc = onvif_civil_to_epoch(y, m, d, H, M, S);
    return cam_utc - (int64_t)time(NULL);
}

int avx_onvif_discover_to(const char *probe_ip, uint16_t probe_port, avx_onvif_device_t *out_devices, int max_devices,
                          int timeout_ms) {
    if (!probe_ip || !out_devices || max_devices <= 0) return -1;

    avx_socket_t sock = socket(AF_INET, SOCK_DGRAM, 0);
    if (!avx_socket_is_valid(sock)) return -1;

    int yes = 1;
    setsockopt(sock, SOL_SOCKET, SO_BROADCAST, (const char *)&yes, sizeof(yes));

    struct sockaddr_in dst;
    memset(&dst, 0, sizeof(dst));
    dst.sin_family = AF_INET;
    dst.sin_port = htons(probe_port);
    if (inet_pton(AF_INET, probe_ip, &dst.sin_addr) != 1) {
        avx_socket_close(sock);
        return -1;
    }

    uint8_t uid[16];
    if (avx_crypto_random_bytes(uid, sizeof(uid)) != 0) memset(uid, 0x33, sizeof(uid));

    char probe[1024];
    int plen =
        snprintf(probe, sizeof(probe),
                 "<?xml version=\"1.0\" encoding=\"utf-8\"?>"
                 "<e:Envelope xmlns:e=\"http://www.w3.org/2003/05/soap-envelope\" "
                 "xmlns:w=\"http://schemas.xmlsoap.org/ws/2004/08/addressing\" "
                 "xmlns:d=\"http://schemas.xmlsoap.org/ws/2005/04/discovery\" "
                 "xmlns:dn=\"http://www.onvif.org/ver10/network/wsdl\">"
                 "<e:Header>"
                 "<w:MessageID>uuid:%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x</w:MessageID>"
                 "<w:To e:mustUnderstand=\"true\">urn:schemas-xmlsoap-org:ws:2005:04:discovery</w:To>"
                 "<w:Action a:mustUnderstand=\"true\" xmlns:a=\"http://schemas.xmlsoap.org/ws/2004/08/addressing\">"
                 "http://schemas.xmlsoap.org/ws/2005/04/discovery/Probe</w:Action>"
                 "</e:Header>"
                 "<e:Body><d:Probe><d:Types>dn:NetworkVideoTransmitter</d:Types></d:Probe></e:Body>"
                 "</e:Envelope>",
                 uid[0], uid[1], uid[2], uid[3], uid[4], uid[5], uid[6], uid[7], uid[8], uid[9], uid[10], uid[11],
                 uid[12], uid[13], uid[14], uid[15]);

    sendto(sock, probe, (int)plen, 0, (struct sockaddr *)&dst, sizeof(dst));

    int count = 0;
    int64_t deadline = avx_time_ms() + (timeout_ms > 0 ? timeout_ms : 800);
    char rx[8192];
    while (count < max_devices) {
        int rem = (int)(deadline - avx_time_ms());
        if (rem <= 0) break;
        avx_pollfd_t pfd = {sock, POLLIN, 0};
        if (avx_poll(&pfd, 1, rem) <= 0) break;

        struct sockaddr_in src;
        avx_socklen_t slen = sizeof(src);
        ssize_t n = recvfrom(sock, rx, sizeof(rx) - 1, 0, (struct sockaddr *)&src, &slen);
        if (n <= 0) continue;
        rx[n] = '\0';

        char xaddrs[512];
        if (!onvif_xml_extract_tag(rx, rx + n, "XAddrs", xaddrs, sizeof(xaddrs)) || xaddrs[0] == '\0') {
            continue;
        }
        /* Take first space-separated URL in XAddrs */
        char *sp = strchr(xaddrs, ' ');
        if (sp) *sp = '\0';

        bool dup = false;
        for (int i = 0; i < count; ++i) {
            if (strcmp(out_devices[i].xaddr, xaddrs) == 0) {
                dup = true;
                break;
            }
        }
        if (dup) continue;

        memset(&out_devices[count], 0, sizeof(out_devices[count]));
        snprintf(out_devices[count].xaddr, sizeof(out_devices[count].xaddr), "%s", xaddrs);
        inet_ntop(AF_INET, &src.sin_addr, out_devices[count].ip, sizeof(out_devices[count].ip));

        char scopes[1024];
        if (onvif_xml_extract_tag(rx, rx + n, "Scopes", scopes, sizeof(scopes))) {
            const char *np = strstr(scopes, "onvif://www.onvif.org/name/");
            if (np) {
                np += 27;
                const char *e = strchr(np, ' ');
                size_t l = e ? (size_t)(e - np) : strlen(np);
                if (l >= sizeof(out_devices[count].name)) l = sizeof(out_devices[count].name) - 1;
                memcpy(out_devices[count].name, np, l);
                out_devices[count].name[l] = '\0';
            }
            const char *hp = strstr(scopes, "onvif://www.onvif.org/hardware/");
            if (hp) {
                hp += 31;
                const char *e = strchr(hp, ' ');
                size_t l = e ? (size_t)(e - hp) : strlen(hp);
                if (l >= sizeof(out_devices[count].hardware)) l = sizeof(out_devices[count].hardware) - 1;
                memcpy(out_devices[count].hardware, hp, l);
                out_devices[count].hardware[l] = '\0';
            }
        }
        count++;
    }

    avx_socket_close(sock);
    return count;
}

int avx_onvif_discover(avx_onvif_device_t *out_devices, int max_devices, int timeout_ms) {
    return avx_onvif_discover_to(ONVIF_WS_DISCOVERY_IP, ONVIF_WS_DISCOVERY_PORT, out_devices, max_devices, timeout_ms);
}

static void onvif_inject_rtsp_creds(char *uri, size_t uri_sz, const char *user, const char *pass) {
    if (!uri || !user || user[0] == '\0' || strncmp(uri, "rtsp://", 7) != 0) return;
    if (strchr(uri + 7, '@') != NULL) return; /* Already has credentials */
    char tmp[512];
    snprintf(tmp, sizeof(tmp), "rtsp://%s:%s@%s", user, pass ? pass : "", uri + 7);
    snprintf(uri, uri_sz, "%s", tmp);
}

static bool onvif_fetch_media2_xaddr(const char *device_xaddr, const char *user, const char *pass, int64_t time_offset,
                                     char *out_xaddr, size_t out_sz, int timeout_ms) {
    out_xaddr[0] = '\0';
    char wsse[1024], soap[2048], resp[16384];
    onvif_build_wsse_header(user, pass, time_offset, wsse, sizeof(wsse));
    snprintf(
        soap, sizeof(soap),
        "<s:Envelope xmlns:s=\"http://www.w3.org/2003/05/soap-envelope\" "
        "xmlns:tds=\"http://www.onvif.org/ver10/device/wsdl\">"
        "%s<s:Body><tds:GetServices><tds:IncludeCapability>false</tds:IncludeCapability></tds:GetServices></s:Body>"
        "</s:Envelope>",
        wsse);
    if (onvif_http_post_soap(device_xaddr, soap, user, pass, resp, sizeof(resp), timeout_ms) != 0) {
        return false;
    }
    const char *ns = strstr(resp, "http://www.onvif.org/ver20/media/wsdl");
    if (!ns) return false;
    return onvif_xml_extract_tag(ns, NULL, "XAddr", out_xaddr, out_sz) && out_xaddr[0] != '\0';
}

static bool onvif_try_media2_stream_uri(const char *media2_xaddr, const char *user, const char *pass,
                                        int64_t time_offset, int profile_index, char *out_token, size_t token_sz,
                                        char *out_uri, size_t uri_sz, int timeout_ms) {
    char wsse[1024], soap[2048], resp[16384];

    onvif_build_wsse_header(user, pass, time_offset, wsse, sizeof(wsse));
    snprintf(soap, sizeof(soap),
             "<s:Envelope xmlns:s=\"http://www.w3.org/2003/05/soap-envelope\" "
             "xmlns:tr2=\"http://www.onvif.org/ver20/media/wsdl\">"
             "%s<s:Body><tr2:GetProfiles/></s:Body></s:Envelope>",
             wsse);
    if (onvif_http_post_soap(media2_xaddr, soap, user, pass, resp, sizeof(resp), timeout_ms) != 0) {
        return false;
    }
    if (!onvif_xml_extract_nth_profile_token(resp, profile_index >= 0 ? profile_index : 0, out_token, token_sz)) {
        return false;
    }

    onvif_build_wsse_header(user, pass, time_offset, wsse, sizeof(wsse));
    snprintf(soap, sizeof(soap),
             "<s:Envelope xmlns:s=\"http://www.w3.org/2003/05/soap-envelope\" "
             "xmlns:tr2=\"http://www.onvif.org/ver20/media/wsdl\">"
             "%s<s:Body><tr2:GetStreamUri>"
             "<tr2:Protocol>RTSP</tr2:Protocol>"
             "<tr2:ProfileToken>%s</tr2:ProfileToken>"
             "</tr2:GetStreamUri></s:Body></s:Envelope>",
             wsse, out_token);
    if (onvif_http_post_soap(media2_xaddr, soap, user, pass, resp, sizeof(resp), timeout_ms) != 0) {
        return false;
    }
    return onvif_xml_extract_tag(resp, NULL, "Uri", out_uri, uri_sz);
}

int avx_onvif_get_stream_uri(const char *device_xaddr, const char *user, const char *pass, int profile_index,
                             avx_onvif_media_info_t *out_info, int timeout_ms) {
    if (!device_xaddr || !out_info) return -1;
    memset(out_info, 0, sizeof(*out_info));

    char wsse[1024], soap[2048], resp[16384];
    int64_t time_offset = (user && user[0] != '\0') ? onvif_fetch_time_offset(device_xaddr, timeout_ms) : 0;

    /* 1. GetCapabilities -> Media & PTZ XAddrs */
    onvif_build_wsse_header(user, pass, time_offset, wsse, sizeof(wsse));
    snprintf(soap, sizeof(soap),
             "<s:Envelope xmlns:s=\"http://www.w3.org/2003/05/soap-envelope\" "
             "xmlns:tds=\"http://www.onvif.org/ver10/device/wsdl\">"
             "%s<s:Body><tds:GetCapabilities><tds:Category>All</tds:Category></tds:GetCapabilities></s:Body>"
             "</s:Envelope>",
             wsse);
    if (onvif_http_post_soap(device_xaddr, soap, user, pass, resp, sizeof(resp), timeout_ms) != 0) {
        return -1;
    }

    const char *media_blk = strstr(resp, "Media");
    if (media_blk) {
        onvif_xml_extract_tag(media_blk, NULL, "XAddr", out_info->media_xaddr, sizeof(out_info->media_xaddr));
    }
    if (out_info->media_xaddr[0] == '\0') {
        snprintf(out_info->media_xaddr, sizeof(out_info->media_xaddr), "%s", device_xaddr);
    }

    const char *ptz_blk = strstr(resp, "PTZ");
    if (ptz_blk) {
        if (onvif_xml_extract_tag(ptz_blk, NULL, "XAddr", out_info->ptz_xaddr, sizeof(out_info->ptz_xaddr)) &&
            out_info->ptz_xaddr[0] != '\0') {
            out_info->has_ptz = true;
        }
    }

    /* 2. Try Media1 (ver10/media/wsdl): GetProfiles -> ProfileToken -> GetStreamUri */
    bool got_stream = false;
    onvif_build_wsse_header(user, pass, time_offset, wsse, sizeof(wsse));
    snprintf(soap, sizeof(soap),
             "<s:Envelope xmlns:s=\"http://www.w3.org/2003/05/soap-envelope\" "
             "xmlns:trt=\"http://www.onvif.org/ver10/media/wsdl\">"
             "%s<s:Body><trt:GetProfiles/></s:Body></s:Envelope>",
             wsse);
    if (onvif_http_post_soap(out_info->media_xaddr, soap, user, pass, resp, sizeof(resp), timeout_ms) == 0 &&
        onvif_xml_extract_nth_profile_token(resp, profile_index >= 0 ? profile_index : 0, out_info->profile_token,
                                            sizeof(out_info->profile_token))) {
        onvif_build_wsse_header(user, pass, time_offset, wsse, sizeof(wsse));
        snprintf(soap, sizeof(soap),
                 "<s:Envelope xmlns:s=\"http://www.w3.org/2003/05/soap-envelope\" "
                 "xmlns:trt=\"http://www.onvif.org/ver10/media/wsdl\" "
                 "xmlns:tt=\"http://www.onvif.org/ver10/schema\">"
                 "%s<s:Body><trt:GetStreamUri>"
                 "<trt:StreamSetup><tt:Stream>RTP-Unicast</tt:Stream>"
                 "<tt:Transport><tt:Protocol>RTSP</tt:Protocol></tt:Transport></trt:StreamSetup>"
                 "<trt:ProfileToken>%s</trt:ProfileToken>"
                 "</trt:GetStreamUri></s:Body></s:Envelope>",
                 wsse, out_info->profile_token);
        if (onvif_http_post_soap(out_info->media_xaddr, soap, user, pass, resp, sizeof(resp), timeout_ms) == 0 &&
            onvif_xml_extract_tag(resp, NULL, "Uri", out_info->rtsp_uri, sizeof(out_info->rtsp_uri))) {
            got_stream = true;
        }
    }

    /* 3. Fallback to Media2 (ver20/media/wsdl) via GetServices for Profile T / H.265 cameras */
    if (!got_stream) {
        char media2_xaddr[256];
        if (onvif_fetch_media2_xaddr(device_xaddr, user, pass, time_offset, media2_xaddr, sizeof(media2_xaddr),
                                     timeout_ms) &&
            onvif_try_media2_stream_uri(media2_xaddr, user, pass, time_offset, profile_index, out_info->profile_token,
                                        sizeof(out_info->profile_token), out_info->rtsp_uri, sizeof(out_info->rtsp_uri),
                                        timeout_ms)) {
            snprintf(out_info->media_xaddr, sizeof(out_info->media_xaddr), "%s", media2_xaddr);
            got_stream = true;
        }
    }

    if (!got_stream) return -1;
    onvif_inject_rtsp_creds(out_info->rtsp_uri, sizeof(out_info->rtsp_uri), user, pass);
    return 0;
}

static float clampf(float v, float lo, float hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

int avx_onvif_ptz_continuous_move(const char *ptz_xaddr, const char *profile_token, const char *user, const char *pass,
                                  float pan_speed, float tilt_speed, float zoom_speed, int timeout_ms) {
    if (!ptz_xaddr || !profile_token) return -1;
    char wsse[1024], soap[2048], resp[4096];
    onvif_build_wsse_header(user, pass, 0, wsse, sizeof(wsse));
    snprintf(soap, sizeof(soap),
             "<s:Envelope xmlns:s=\"http://www.w3.org/2003/05/soap-envelope\" "
             "xmlns:tptz=\"http://www.onvif.org/ver20/ptz/wsdl\" "
             "xmlns:tt=\"http://www.onvif.org/ver10/schema\">"
             "%s<s:Body><tptz:ContinuousMove>"
             "<tptz:ProfileToken>%s</tptz:ProfileToken>"
             "<tptz:Velocity>"
             "<tt:PanTilt x=\"%.3f\" y=\"%.3f\"/>"
             "<tt:Zoom x=\"%.3f\"/>"
             "</tptz:Velocity>"
             "</tptz:ContinuousMove></s:Body></s:Envelope>",
             wsse, profile_token, clampf(pan_speed, -1.0f, 1.0f), clampf(tilt_speed, -1.0f, 1.0f),
             clampf(zoom_speed, -1.0f, 1.0f));
    return onvif_http_post_soap(ptz_xaddr, soap, user, pass, resp, sizeof(resp), timeout_ms);
}

int avx_onvif_ptz_absolute_move(const char *ptz_xaddr, const char *profile_token, const char *user, const char *pass,
                                float pan, float tilt, float zoom, int timeout_ms) {
    if (!ptz_xaddr || !profile_token) return -1;
    char wsse[1024], soap[2048], resp[4096];
    onvif_build_wsse_header(user, pass, 0, wsse, sizeof(wsse));
    snprintf(soap, sizeof(soap),
             "<s:Envelope xmlns:s=\"http://www.w3.org/2003/05/soap-envelope\" "
             "xmlns:tptz=\"http://www.onvif.org/ver20/ptz/wsdl\" "
             "xmlns:tt=\"http://www.onvif.org/ver10/schema\">"
             "%s<s:Body><tptz:AbsoluteMove>"
             "<tptz:ProfileToken>%s</tptz:ProfileToken>"
             "<tptz:Position>"
             "<tt:PanTilt x=\"%.3f\" y=\"%.3f\"/>"
             "<tt:Zoom x=\"%.3f\"/>"
             "</tptz:Position>"
             "</tptz:AbsoluteMove></s:Body></s:Envelope>",
             wsse, profile_token, clampf(pan, -1.0f, 1.0f), clampf(tilt, -1.0f, 1.0f), clampf(zoom, 0.0f, 1.0f));
    return onvif_http_post_soap(ptz_xaddr, soap, user, pass, resp, sizeof(resp), timeout_ms);
}

int avx_onvif_ptz_stop(const char *ptz_xaddr, const char *profile_token, const char *user, const char *pass,
                       bool stop_pan_tilt, bool stop_zoom, int timeout_ms) {
    if (!ptz_xaddr || !profile_token) return -1;
    char wsse[1024], soap[2048], resp[4096];
    onvif_build_wsse_header(user, pass, 0, wsse, sizeof(wsse));
    snprintf(soap, sizeof(soap),
             "<s:Envelope xmlns:s=\"http://www.w3.org/2003/05/soap-envelope\" "
             "xmlns:tptz=\"http://www.onvif.org/ver20/ptz/wsdl\">"
             "%s<s:Body><tptz:Stop>"
             "<tptz:ProfileToken>%s</tptz:ProfileToken>"
             "<tptz:PanTilt>%s</tptz:PanTilt>"
             "<tptz:Zoom>%s</tptz:Zoom>"
             "</tptz:Stop></s:Body></s:Envelope>",
             wsse, profile_token, stop_pan_tilt ? "true" : "false", stop_zoom ? "true" : "false");
    return onvif_http_post_soap(ptz_xaddr, soap, user, pass, resp, sizeof(resp), timeout_ms);
}

int avx_onvif_ptz_goto_preset(const char *ptz_xaddr, const char *profile_token, const char *user, const char *pass,
                              const char *preset_token, int timeout_ms) {
    if (!ptz_xaddr || !profile_token || !preset_token) return -1;
    char wsse[1024], soap[2048], resp[4096];
    onvif_build_wsse_header(user, pass, 0, wsse, sizeof(wsse));
    snprintf(soap, sizeof(soap),
             "<s:Envelope xmlns:s=\"http://www.w3.org/2003/05/soap-envelope\" "
             "xmlns:tptz=\"http://www.onvif.org/ver20/ptz/wsdl\">"
             "%s<s:Body><tptz:GotoPreset>"
             "<tptz:ProfileToken>%s</tptz:ProfileToken>"
             "<tptz:PresetToken>%s</tptz:PresetToken>"
             "</tptz:GotoPreset></s:Body></s:Envelope>",
             wsse, profile_token, preset_token);
    return onvif_http_post_soap(ptz_xaddr, soap, user, pass, resp, sizeof(resp), timeout_ms);
}
