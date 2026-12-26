/*
 * SPDX-License-Identifier: AGPL-3.0-or-later WITH Classpath-exception-2.0
 * Copyright (c) 2026 Saif Mukhtar
 *
 * OpenAVX - Open Audio-Video eXchange
 * src/avx_find.c - Network source discovery (mDNS and discovery server client)
 */

#define _GNU_SOURCE
#include "avx_internal.h"
#include "avx_discovery_server.h"
#include "avx_wire.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#if defined(AVX_OS_POSIX)
#include <ifaddrs.h>
#include <net/if.h>
#endif

/* Binds UDP socket to target multicast discovery port with SO_REUSEADDR/SO_REUSEPORT and joins 224.0.0.251 on all
 * active interfaces. */
avx_socket_t avx_mcast_open_listener_socket(uint16_t port, bool allow_ephemeral_fallback) {
    avx_socket_t sock = socket(AF_INET, SOCK_DGRAM, 0);
    if (sock == AVX_INVALID_SOCKET) return AVX_INVALID_SOCKET;

    int reuse = 1;
    setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, (const char *)&reuse, sizeof(reuse));
#ifdef SO_REUSEPORT
    setsockopt(sock, SOL_SOCKET, SO_REUSEPORT, (const char *)&reuse, sizeof(reuse));
#endif

    avx_socket_set_nonblocking(sock, true);

    struct sockaddr_in bind_addr;
    memset(&bind_addr, 0, sizeof(bind_addr));
    bind_addr.sin_family = AF_INET;
    bind_addr.sin_port = htons(port);
    bind_addr.sin_addr.s_addr = htonl(INADDR_ANY);

    if (bind(sock, (struct sockaddr *)&bind_addr, sizeof(bind_addr)) < 0) {
        if (!allow_ephemeral_fallback) {
            avx_socket_close(sock);
            return AVX_INVALID_SOCKET;
        }
        /* Fall back to ephemeral port if 5353 is already held exclusively */
        bind_addr.sin_port = 0;
        if (bind(sock, (struct sockaddr *)&bind_addr, sizeof(bind_addr)) < 0) {
            avx_socket_close(sock);
            return AVX_INVALID_SOCKET;
        }
    }

    struct ip_mreq mreq;
    memset(&mreq, 0, sizeof(mreq));
    inet_pton(AF_INET, AVX_MDNS_MCAST_ADDR, &mreq.imr_multiaddr);
    mreq.imr_interface.s_addr = htonl(INADDR_ANY);
    setsockopt(sock, IPPROTO_IP, IP_ADD_MEMBERSHIP, (const char *)&mreq, sizeof(mreq));

#if defined(AVX_OS_POSIX)
    /* Also join multicast group on all active physical/operational interfaces */
    struct ifaddrs *ifaddr = NULL, *ifa = NULL;
    if (getifaddrs(&ifaddr) == 0) {
        for (ifa = ifaddr; ifa != NULL; ifa = ifa->ifa_next) {
            if (!ifa->ifa_addr || ifa->ifa_addr->sa_family != AF_INET) continue;
            if (!(ifa->ifa_flags & IFF_UP) || (ifa->ifa_flags & IFF_LOOPBACK)) continue;
            struct sockaddr_in *s4 = (struct sockaddr_in *)ifa->ifa_addr;
            struct ip_mreq if_mreq;
            memset(&if_mreq, 0, sizeof(if_mreq));
            inet_pton(AF_INET, AVX_MDNS_MCAST_ADDR, &if_mreq.imr_multiaddr);
            if_mreq.imr_interface = s4->sin_addr;
            setsockopt(sock, IPPROTO_IP, IP_ADD_MEMBERSHIP, (const char *)&if_mreq, sizeof(if_mreq));
        }
        freeifaddrs(ifaddr);
    }
#endif

    uint8_t loop = 1;
    setsockopt(sock, IPPROTO_IP, IP_MULTICAST_LOOP, (const char *)&loop, sizeof(loop));

    /* Also join on loopback interface explicitly for local processes / test suites */
    struct in_addr loop_addr;
    loop_addr.s_addr = htonl(INADDR_LOOPBACK);
    struct ip_mreq lo_mreq;
    memset(&lo_mreq, 0, sizeof(lo_mreq));
    inet_pton(AF_INET, AVX_MDNS_MCAST_ADDR, &lo_mreq.imr_multiaddr);
    lo_mreq.imr_interface = loop_addr;
    setsockopt(sock, IPPROTO_IP, IP_ADD_MEMBERSHIP, (const char *)&lo_mreq, sizeof(lo_mreq));

    return sock;
}

/* Sends an mDNS datagram across all active multicast-capable IPv4 interfaces, falling back to default route. */
static ssize_t avx_mdns_sendto_all_ifs(avx_socket_t sock, const void *pkt, size_t len,
                                       const struct sockaddr_in *mcast_addr) {
    ssize_t sent = -1;
#if defined(AVX_OS_POSIX)
    struct ifaddrs *ifaddr = NULL, *ifa = NULL;
    if (getifaddrs(&ifaddr) == 0) {
        for (ifa = ifaddr; ifa != NULL; ifa = ifa->ifa_next) {
            if (!ifa->ifa_addr || ifa->ifa_addr->sa_family != AF_INET) continue;
            if (!(ifa->ifa_flags & IFF_UP) || (ifa->ifa_flags & IFF_LOOPBACK)) continue;
            if (!(ifa->ifa_flags & IFF_MULTICAST)) continue;
            struct sockaddr_in *s4 = (struct sockaddr_in *)ifa->ifa_addr;
            setsockopt(sock, IPPROTO_IP, IP_MULTICAST_IF, (const char *)&s4->sin_addr, sizeof(s4->sin_addr));
            ssize_t s =
                sendto(sock, (const char *)pkt, (int)len, 0, (const struct sockaddr *)mcast_addr, sizeof(*mcast_addr));
            if (s > 0) sent = s;
        }
        freeifaddrs(ifaddr);
    }
    struct in_addr any_if;
    any_if.s_addr = htonl(INADDR_ANY);
    setsockopt(sock, IPPROTO_IP, IP_MULTICAST_IF, (const char *)&any_if, sizeof(any_if));
#endif
    if (sent <= 0) {
        sent = sendto(sock, (const char *)pkt, (int)len, 0, (const struct sockaddr *)mcast_addr, sizeof(*mcast_addr));
    }
    return sent;
}

/* Transmits RFC 6762 mDNS PTR query to both UDP 5353 and OpenAVX LAN discovery port 5959. */
static void avx_mdns_send_query(avx_socket_t sock, const char *service_str) {
    if (sock == AVX_INVALID_SOCKET) return;

    struct sockaddr_in mcast_addr;
    memset(&mcast_addr, 0, sizeof(mcast_addr));
    mcast_addr.sin_family = AF_INET;
    mcast_addr.sin_port = htons(AVX_MDNS_PORT);
    inet_pton(AF_INET, AVX_MDNS_MCAST_ADDR, &mcast_addr.sin_addr);

    uint8_t qpkt[256];
    memset(qpkt, 0, sizeof(qpkt));

    /* Header: ID=0, Flags=0, Questions=1, Answers=0 */
    qpkt[4] = 0x00;
    qpkt[5] = 0x01;

    const char *svc = (service_str && service_str[0]) ? service_str : OAVX_WIRE_MDNS_SERVICE;
    size_t enc_len = avx_wire_encode_dns_service(svc, &qpkt[12], sizeof(qpkt) - 16);
    if (enc_len == 0) return;
    size_t idx = 12 + enc_len;

    /* QTYPE: PTR (12) */
    qpkt[idx++] = 0x00;
    qpkt[idx++] = 0x0c;
    /* QCLASS: IN (1) */
    qpkt[idx++] = 0x00;
    qpkt[idx++] = 0x01;

    avx_mdns_sendto_all_ifs(sock, qpkt, idx, &mcast_addr);
    mcast_addr.sin_port = htons(AVX_LAN_DISCOVERY_PORT);
    avx_mdns_sendto_all_ifs(sock, qpkt, idx, &mcast_addr);
}

/* Advances past an uncompressed or pointer-compressed DNS domain name. */
static bool avx_dns_skip_name(const uint8_t *pkt, size_t n, size_t off, size_t *out_end) {
    while (off < n) {
        uint8_t len = pkt[off];
        if (len == 0) {
            *out_end = off + 1;
            return true;
        }
        if ((len & 0xC0u) == 0xC0u) {
            if (off + 2 > n) return false;
            *out_end = off + 2;
            return true;
        }
        if (len > 63) return false;
        off += 1 + (size_t)len;
    }
    return false;
}

/* Parses incoming mDNS/LAN discovery response packets on one socket and updates source cache. */
static void avx_find_drain_mcast_sock(avx_find_ctx_t *slot, avx_socket_t sock) {
    if (!slot || sock == AVX_INVALID_SOCKET) return;

    uint8_t pkt[2048];
    struct sockaddr_in from;

    while (1) {
        memset(&from, 0, sizeof(from));
        socklen_t from_len = sizeof(from);
        ssize_t n = recvfrom(sock, pkt, sizeof(pkt), 0, (struct sockaddr *)&from, &from_len);
        if (n <= 12) break;

        uint16_t flags = (uint16_t)((pkt[2] << 8) | pkt[3]);
        if ((flags & 0x8000) == 0) continue; /* Not a response */

        char ip_str[64] = "127.0.0.1";
        if (from.sin_family == AF_INET) {
            inet_ntop(AF_INET, &from.sin_addr, ip_str, sizeof(ip_str));
        }

        const char *svc = slot->wire_profile.mdns_service ? slot->wire_profile.mdns_service : OAVX_WIRE_MDNS_SERVICE;
        uint8_t s_target_service[128];
        size_t s_target_len = avx_wire_encode_dns_service(svc, s_target_service, sizeof(s_target_service));
        if (s_target_len > 1) s_target_len--; /* Match label prefix without null byte */

        char found_name[256] = {0};
        uint16_t found_port = 0;

        uint16_t qdcount = (uint16_t)((pkt[4] << 8) | pkt[5]);
        uint16_t ancount = (uint16_t)((pkt[6] << 8) | pkt[7]);
        uint16_t nscount = (uint16_t)((pkt[8] << 8) | pkt[9]);
        uint16_t arcount = (uint16_t)((pkt[10] << 8) | pkt[11]);

        size_t off = 12;
        bool parse_ok = true;
        for (uint16_t q = 0; q < qdcount; ++q) {
            if (!avx_dns_skip_name(pkt, (size_t)n, off, &off) || off + 4 > (size_t)n) {
                parse_ok = false;
                break;
            }
            off += 4; /* QTYPE + QCLASS */
        }

        uint32_t total_rr = (uint32_t)ancount + (uint32_t)nscount + (uint32_t)arcount;
        for (uint32_t rr = 0; parse_ok && rr < total_rr && off < (size_t)n; ++rr) {
            size_t rr_name_off = off;
            if (!avx_dns_skip_name(pkt, (size_t)n, off, &off) || off + 10 > (size_t)n) {
                break;
            }
            size_t rr_name_len = off - rr_name_off;
            uint16_t rtype = (uint16_t)((pkt[off] << 8) | pkt[off + 1]);
            uint16_t rdlen = (uint16_t)((pkt[off + 8] << 8) | pkt[off + 9]);
            size_t rdata = off + 10;
            if (rdata + rdlen > (size_t)n) break;

            if (rtype == 0x000c && rdlen > 1 && s_target_len > 0 && rr_name_len >= s_target_len &&
                memcmp(&pkt[rr_name_off], s_target_service, s_target_len) == 0) {
                uint8_t nlen = pkt[rdata];
                if (nlen > 0 && nlen < 64 && (size_t)nlen + 1 <= rdlen) {
                    memcpy(found_name, &pkt[rdata + 1], nlen);
                    found_name[nlen] = '\0';
                }
            } else if (rtype == 0x0021 && rdlen >= 6 && found_port == 0) {
                bool svc_match = (s_target_len == 0);
                if (!svc_match && rr_name_len >= s_target_len) {
                    for (size_t k = 0; k + s_target_len <= rr_name_len; ++k) {
                        if (memcmp(&pkt[rr_name_off + k], s_target_service, s_target_len) == 0) {
                            svc_match = true;
                            break;
                        }
                    }
                }
                if (svc_match) {
                    uint16_t p = (uint16_t)((pkt[rdata + 4] << 8) | pkt[rdata + 5]);
                    if (p > 0) found_port = p;
                }
            }

            off = rdata + rdlen;
        }

        if (found_name[0] != '\0') {
            if (found_port == 0)
                found_port = slot->wire_profile.base_port ? slot->wire_profile.base_port : AVX_DEFAULT_PORT;

            char url[256];
            snprintf(url, sizeof(url), "%s:%u", ip_str, found_port);

            bool exists = false;
            for (uint32_t s = 0; s < slot->num_sources; ++s) {
                if (strcmp(slot->source_names[s], found_name) == 0 && strcmp(slot->source_urls[s], url) == 0) {
                    exists = true;
                    break;
                }
            }

            if (!exists && slot->num_sources < 64) {
                uint32_t idx = slot->num_sources++;
                snprintf(slot->source_names[idx], sizeof(slot->source_names[idx]), "%s", found_name);
                snprintf(slot->source_urls[idx], sizeof(slot->source_urls[idx]), "%s", url);
                slot->sources[idx].name = slot->source_names[idx];
                slot->sources[idx].address = slot->source_urls[idx];
                slot->sources[idx].port = found_port;
                slot->sources[idx].group = NULL;
            }
        }
    }
}

static void avx_find_drain_mdns(avx_find_ctx_t *slot) {
    if (!slot) return;
    avx_find_drain_mcast_sock(slot, slot->mdns_sock);
    avx_find_drain_mcast_sock(slot, slot->lan_sock);
}

OPENAVX_API avx_find_instance_t avx_find_create(const avx_find_config_t *p_create_settings) {
    avx_mutex_lock(&g_avx_state.global_lock);
    if (!g_avx_state.initialized) {
        avx_mutex_unlock(&g_avx_state.global_lock);
        avx_engine_initialize();
        avx_mutex_lock(&g_avx_state.global_lock);
    }

    avx_find_ctx_t *slot = NULL;
    for (int i = 0; i < AVX_MAX_SESSIONS; ++i) {
        if (!g_avx_state.find_slots[i].in_use) {
            slot = &g_avx_state.find_slots[i];
            memset(slot, 0, sizeof(*slot));
            slot->in_use = true;
            break;
        }
    }
    avx_mutex_unlock(&g_avx_state.global_lock);

    if (!slot) return NULL;

    avx_mutex_init(&slot->lock);
    slot->show_local_sources = p_create_settings ? p_create_settings->show_local_sources : true;

    const char *group_env = getenv("OPENAVX_GROUPS");
    const avx_config_t *cfg = avx_config_get();

    if (p_create_settings && p_create_settings->groups && p_create_settings->groups[0] != '\0') {
        snprintf(slot->groups, sizeof(slot->groups), "%.255s", p_create_settings->groups);
    } else if (group_env && group_env[0] != '\0') {
        snprintf(slot->groups, sizeof(slot->groups), "%.255s", group_env);
    } else if (cfg && cfg->channels_subscribe[0] != '\0') {
        snprintf(slot->groups, sizeof(slot->groups), "%.255s", cfg->channels_subscribe);
    }

    if (p_create_settings && p_create_settings->extra_ips && p_create_settings->extra_ips[0] != '\0') {
        snprintf(slot->extra_ips, sizeof(slot->extra_ips), "%.255s", p_create_settings->extra_ips);
    } else if (cfg && cfg->static_peers[0] != '\0') {
        snprintf(slot->extra_ips, sizeof(slot->extra_ips), "%.255s", cfg->static_peers);
    }

    const oavx_wire_profile_t *wp = (p_create_settings && p_create_settings->wire_profile)
                                        ? p_create_settings->wire_profile
                                        : avx_wire_get_active_profile();
    slot->wire_profile = *wp;

    slot->mdns_sock = avx_mcast_open_listener_socket(AVX_MDNS_PORT, true);
    slot->lan_sock = avx_mcast_open_listener_socket(AVX_LAN_DISCOVERY_PORT, false);
    avx_socket_t qsock = (slot->mdns_sock != AVX_INVALID_SOCKET) ? slot->mdns_sock : slot->lan_sock;
    if (qsock != AVX_INVALID_SOCKET) {
        avx_mdns_send_query(qsock, slot->wire_profile.mdns_service);
    }

    return (avx_find_instance_t)slot;
}

OPENAVX_API void avx_find_destroy(avx_find_instance_t p_instance) {
    if (!p_instance) return;
    avx_find_ctx_t *slot = (avx_find_ctx_t *)p_instance;

    avx_mutex_lock(&slot->lock);
    if (slot->mdns_sock != AVX_INVALID_SOCKET) {
        avx_socket_close(slot->mdns_sock);
        slot->mdns_sock = AVX_INVALID_SOCKET;
    }
    if (slot->lan_sock != AVX_INVALID_SOCKET) {
        avx_socket_close(slot->lan_sock);
        slot->lan_sock = AVX_INVALID_SOCKET;
    }
    avx_mutex_unlock(&slot->lock);
    avx_mutex_destroy(&slot->lock);

    avx_mutex_lock(&g_avx_state.global_lock);
    slot->in_use = false;
    avx_mutex_unlock(&g_avx_state.global_lock);
}

/* Refreshes stream registry by draining local mDNS multicast responses and querying central discovery servers. */
static void avx_find_refresh_sources(avx_find_ctx_t *slot) {
    if (!slot) return;

    /* Prevent concurrent discovery queries from blocking concurrent callers */
    if (__sync_lock_test_and_set(&slot->refresh_in_progress, 1) != 0) {
        return;
    }

    /* 1. Snapshot active local senders under global_lock without holding slot->lock
     * (Eliminates ABBA lock order inversion between slot->lock and global_lock) */
    struct {
        char name[256];
        uint16_t port;
        const char *group;
    } local_senders[AVX_MAX_SESSIONS];
    memset(local_senders, 0, sizeof(local_senders));
    int num_local_senders = 0;

    bool show_local = false;
    char extra_ips_copy[256] = {0};
    avx_mutex_lock(&slot->lock);
    show_local = slot->show_local_sources;
    if (slot->extra_ips[0]) {
        snprintf(extra_ips_copy, sizeof(extra_ips_copy), "%s", slot->extra_ips);
    }
    avx_mutex_unlock(&slot->lock);

    if (show_local) {
        avx_mutex_lock(&g_avx_state.global_lock);
        for (int i = 0; i < AVX_MAX_SESSIONS; ++i) {
            avx_send_ctx_t *s = &g_avx_state.send_slots[i];
            if (s->in_use && avx_atomic_load_bool(&s->running) && s->port > 0 && num_local_senders < AVX_MAX_SESSIONS) {
                snprintf(local_senders[num_local_senders].name, sizeof(local_senders[num_local_senders].name), "%s",
                         s->name);
                local_senders[num_local_senders].port = s->port;
                local_senders[num_local_senders].group = s->groups;
                num_local_senders++;
            }
        }
        avx_mutex_unlock(&g_avx_state.global_lock);
    }

    /* 2. Query Centralized Discovery Server(s) outside of any lock
     * (Prevents blocking network I/O from stalling concurrent finder callers):
     * 1. OPENAVX_DISCOVERY_SERVER environment variable
     * 2. cfg->discovery_servers from openavx.json
     * 3. extra_ips_copy (if provided)
     */
    char rem_names[64][256];
    char rem_urls[64][256];
    uint16_t rem_ports[64];
    int total_rem = 0;

    const char *ds_env = getenv("OPENAVX_DISCOVERY_SERVER");
    const avx_config_t *cfg = avx_config_get();
    const char *ds_targets = (ds_env && ds_env[0] != '\0')
                                 ? ds_env
                                 : (cfg && cfg->discovery_servers[0] != '\0' ? cfg->discovery_servers : extra_ips_copy);

    if (ds_targets && ds_targets[0] != '\0') {
        char targets_copy[512];
        snprintf(targets_copy, sizeof(targets_copy), "%s", ds_targets);

        char *saveptr = NULL;
        char *token = strtok_r(targets_copy, ",; \t", &saveptr);
        while (token && total_rem < 64) {
            char srv_ip[64] = "127.0.0.1";
            uint16_t srv_port = AVX_DISCOVERY_SERVER_DEFAULT_PORT;
            char *colon = strchr(token, ':');
            if (colon) {
                *colon = '\0';
                srv_port = (uint16_t)atoi(colon + 1);
            }
            snprintf(srv_ip, sizeof(srv_ip), "%s", token);

            char batch_names[32][256];
            char batch_urls[32][256];
            int n_rem = avx_discovery_client_query(srv_ip, srv_port, batch_names, batch_urls, 32);
            for (int i = 0; i < n_rem && total_rem < 64; ++i) {
                snprintf(rem_names[total_rem], sizeof(rem_names[total_rem]), "%.255s", batch_names[i]);
                snprintf(rem_urls[total_rem], sizeof(rem_urls[total_rem]), "%.255s", batch_urls[i]);
                rem_ports[total_rem] = srv_port;
                total_rem++;
            }
            token = strtok_r(NULL, ",; \t", &saveptr);
        }
    }

    /* 3. Acquire slot->lock strictly to merge discovered endpoints in-memory and drain mDNS */
    avx_mutex_lock(&slot->lock);

    /* Merge local senders */
    for (int i = 0; i < num_local_senders; ++i) {
        bool found = false;
        for (uint32_t n = 0; n < slot->num_sources; ++n) {
            if (strcmp(slot->source_names[n], local_senders[i].name) == 0) {
                found = true;
                break;
            }
        }
        if (!found && slot->num_sources < 64) {
            uint32_t idx = slot->num_sources++;
            snprintf(slot->source_names[idx], sizeof(slot->source_names[idx]), "%.255s", local_senders[i].name);
            snprintf(slot->source_urls[idx], sizeof(slot->source_urls[idx]), "127.0.0.1:%u", local_senders[i].port);
            slot->sources[idx].name = slot->source_names[idx];
            slot->sources[idx].address = slot->source_urls[idx];
            slot->sources[idx].port = local_senders[i].port;
            slot->sources[idx].group = local_senders[i].group;
        }
    }

    /* Merge remote centralized sources */
    for (int i = 0; i < total_rem; ++i) {
        bool found = false;
        for (uint32_t n = 0; n < slot->num_sources; ++n) {
            if (strcmp(slot->source_names[n], rem_names[i]) == 0) {
                found = true;
                break;
            }
        }
        if (!found && slot->num_sources < 64) {
            uint32_t idx = slot->num_sources++;
            snprintf(slot->source_names[idx], sizeof(slot->source_names[idx]), "%.255s", rem_names[i]);
            snprintf(slot->source_urls[idx], sizeof(slot->source_urls[idx]), "%.255s", rem_urls[i]);
            slot->sources[idx].name = slot->source_names[idx];
            slot->sources[idx].address = slot->source_urls[idx];
            slot->sources[idx].port = rem_ports[i];
            slot->sources[idx].group = NULL;
        }
    }

    /* Drain and parse any incoming mDNS multicast response datagrams (RFC 6762 / UDP 5353) */
    avx_find_drain_mdns(slot);

    avx_mutex_unlock(&slot->lock);
    slot->refresh_in_progress = 0;
}

OPENAVX_API const oavx_endpoint_t *avx_find_get_sources(avx_find_instance_t p_instance, uint32_t *p_no_sources) {
    if (!p_instance || !p_no_sources) return NULL;
    avx_find_ctx_t *slot = (avx_find_ctx_t *)p_instance;

    avx_find_refresh_sources(slot);

    avx_mutex_lock(&slot->lock);
    *p_no_sources = slot->num_sources;
    const oavx_endpoint_t *p_src = slot->num_sources > 0 ? slot->sources : NULL;
    avx_mutex_unlock(&slot->lock);

    return p_src;
}

bool avx_find_wait(avx_find_instance_t p_instance, uint32_t timeout_in_ms) {
    if (!p_instance) return false;
    avx_find_ctx_t *slot = (avx_find_ctx_t *)p_instance;

    uint32_t elapsed = 0;
    while (elapsed < timeout_in_ms) {
        avx_find_refresh_sources(slot);

        avx_mutex_lock(&slot->lock);
        uint32_t count = slot->num_sources;
        avx_socket_t msock = (slot->mdns_sock != AVX_INVALID_SOCKET) ? slot->mdns_sock : slot->lan_sock;
        const char *svc = slot->wire_profile.mdns_service;
        avx_mutex_unlock(&slot->lock);

        if (count > 0) return true;

        /* Periodically broadcast mDNS PTR query to wake up any silent LAN sources */
        if (msock != AVX_INVALID_SOCKET && (elapsed % 200) == 0) {
            avx_mdns_send_query(msock, svc);
        }

        avx_sleep_ms(10);
        elapsed += 10;
    }

    avx_find_refresh_sources(slot);
    avx_mutex_lock(&slot->lock);
    bool has_sources = slot->num_sources > 0;
    avx_mutex_unlock(&slot->lock);

    return has_sources;
}

/* Broadcasts gratuitous mDNS announcement records across all local interfaces advertising the sender stream. */
int avx_mdns_broadcast_source_ex(const char *name, uint16_t port, const char *bind_ip) {
    avx_socket_t sock = socket(AF_INET, SOCK_DGRAM, 0);
    if (sock == AVX_INVALID_SOCKET) return -1;
    avx_socket_set_nosigpipe(sock);

    uint8_t mcast_loop = 1;
    setsockopt(sock, IPPROTO_IP, IP_MULTICAST_LOOP, (const char *)&mcast_loop, sizeof(mcast_loop));
    uint8_t mcast_ttl = 255;
    setsockopt(sock, IPPROTO_IP, IP_MULTICAST_TTL, (const char *)&mcast_ttl, sizeof(mcast_ttl));

    uint32_t src_ip_net = htonl(0x7F000001);
    bool explicit_bind = false;
    if (bind_ip && bind_ip[0] != '\0' && strcmp(bind_ip, "0.0.0.0") != 0) {
        struct in_addr if_addr;
        if (inet_pton(AF_INET, bind_ip, &if_addr) > 0) {
            setsockopt(sock, IPPROTO_IP, IP_MULTICAST_IF, (const char *)&if_addr, sizeof(if_addr));
            src_ip_net = if_addr.s_addr;
            explicit_bind = true;
        }
    }

    struct sockaddr_in mcast_addr;
    memset(&mcast_addr, 0, sizeof(mcast_addr));
    mcast_addr.sin_family = AF_INET;
    mcast_addr.sin_port = htons(AVX_MDNS_PORT);
    inet_pton(AF_INET, AVX_MDNS_MCAST_ADDR, &mcast_addr.sin_addr);

    const oavx_wire_profile_t *prof = avx_wire_get_active_profile();
    const char *svc = prof->mdns_service ? prof->mdns_service : OAVX_WIRE_MDNS_SERVICE;

    uint8_t pkt[1024];
    memset(pkt, 0, sizeof(pkt));

    /* Header: ID=0, Flags=0x8400 (Response, Authoritative), Questions=0, Answers=1, Auth=0, Addl=1 */
    pkt[2] = 0x84;
    pkt[3] = 0x00;
    pkt[6] = 0x00;
    pkt[7] = 0x01; /* 1 Answer (PTR) */
    pkt[10] = 0x00;
    pkt[11] = 0x01; /* 1 Additional (SRV) */

    size_t idx = 12;
    size_t svc_labels_len = avx_wire_encode_dns_service(svc, &pkt[idx], sizeof(pkt) - idx - 64);
    if (svc_labels_len == 0) {
        avx_socket_close(sock);
        return -1;
    }
    idx += svc_labels_len;

    /* Type: PTR (12), Class: IN (1), TTL: 120s */
    pkt[idx++] = 0x00;
    pkt[idx++] = 0x0c;
    pkt[idx++] = 0x00;
    pkt[idx++] = 0x01;
    pkt[idx++] = 0x00;
    pkt[idx++] = 0x00;
    pkt[idx++] = 0x00;
    pkt[idx++] = 0x78;

    /* Data: target domain name: len + Name + svc_labels */
    const char *src_name = (name && name[0]) ? name : "openavx";
    size_t name_len = strlen(src_name);
    if (name_len > 63) name_len = 63;
    size_t rd_len = 1 + name_len + svc_labels_len;
    pkt[idx++] = (uint8_t)(rd_len >> 8);
    pkt[idx++] = (uint8_t)(rd_len & 0xff);

    pkt[idx++] = (uint8_t)name_len;
    memcpy(&pkt[idx], src_name, name_len);
    idx += name_len;

    memcpy(&pkt[idx], &pkt[12], svc_labels_len);
    idx += svc_labels_len;

    /* Additional 1: SRV Record announcing Port */
    /* Name: len + Name + svc_labels */
    pkt[idx++] = (uint8_t)name_len;
    memcpy(&pkt[idx], src_name, name_len);
    idx += name_len;

    memcpy(&pkt[idx], &pkt[12], svc_labels_len);
    idx += svc_labels_len;

    /* Type: SRV (33 / 0x0021), Class: IN (1), TTL: 120s */
    pkt[idx++] = 0x00;
    pkt[idx++] = 0x21;
    pkt[idx++] = 0x00;
    pkt[idx++] = 0x01;
    pkt[idx++] = 0x00;
    pkt[idx++] = 0x00;
    pkt[idx++] = 0x00;
    pkt[idx++] = 0x78;

    /* SRV Target: oavx-src.local */
    static const uint8_t s_target_host[] = {8, 'o', 'a', 'v', 'x', '-', 's', 'r', 'c', 5, 'l', 'o', 'c', 'a', 'l', 0};
    uint16_t srv_port = port ? port : (prof->base_port ? prof->base_port : AVX_DEFAULT_PORT);
    size_t srv_rd_len = 2 + 2 + 2 + sizeof(s_target_host);
    pkt[idx++] = (uint8_t)(srv_rd_len >> 8);
    pkt[idx++] = (uint8_t)(srv_rd_len & 0xff);

    pkt[idx++] = 0x00;
    pkt[idx++] = 0x00; /* Priority 0 */
    pkt[idx++] = 0x00;
    pkt[idx++] = 0x00; /* Weight 0 */
    pkt[idx++] = (uint8_t)(srv_port >> 8);
    pkt[idx++] = (uint8_t)(srv_port & 0xff);

    memcpy(&pkt[idx], s_target_host, sizeof(s_target_host));
    idx += sizeof(s_target_host);

    ssize_t sent =
        explicit_bind ? sendto(sock, (const char *)pkt, (int)idx, 0, (struct sockaddr *)&mcast_addr, sizeof(mcast_addr))
                      : avx_mdns_sendto_all_ifs(sock, pkt, idx, &mcast_addr);
    if (sent <= 0) {
        /* Fall back to loopback interface if no default multicast route exists (macOS/BSD/CI VMs) */
        struct in_addr lo_if;
        lo_if.s_addr = htonl(INADDR_LOOPBACK);
        setsockopt(sock, IPPROTO_IP, IP_MULTICAST_IF, (const char *)&lo_if, sizeof(lo_if));
        sent = sendto(sock, (const char *)pkt, (int)idx, 0, (struct sockaddr *)&mcast_addr, sizeof(mcast_addr));
    }

    /* Also broadcast on dedicated OpenAVX LAN discovery port 5959 (avoids avahi-daemon port-5353 conflicts) */
    mcast_addr.sin_port = htons(AVX_LAN_DISCOVERY_PORT);
    ssize_t lan_sent =
        explicit_bind ? sendto(sock, (const char *)pkt, (int)idx, 0, (struct sockaddr *)&mcast_addr, sizeof(mcast_addr))
                      : avx_mdns_sendto_all_ifs(sock, pkt, idx, &mcast_addr);
    if (lan_sent > sent) sent = lan_sent;

    avx_socket_close(sock);

    if (sent > 0) {
        avx_trace_packet("[TX]", "mDNS ANNOUNCE", pkt, idx);
        avx_pcap_write_udp(src_ip_net, 5353, htonl(0xE00000FB), 5353, pkt, idx);
        return 0;
    }
    return -1;
}

int avx_mdns_broadcast_source(const char *name, uint16_t port) {
    return avx_mdns_broadcast_source_ex(name, port, NULL);
}
