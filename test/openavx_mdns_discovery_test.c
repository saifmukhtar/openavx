/*
 * SPDX-License-Identifier: AGPL-3.0-or-later WITH Classpath-exception-2.0
 * Copyright (c) 2026 Saif Mukhtar
 *
 * OpenAVX - Open Audio-Video eXchange
 * test/openavx_mdns_discovery_test.c - Passive LAN mDNS Listener Verification Suite
 */

#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>
#include <unistd.h>
#include <time.h>

#include "openavx.h"

/* Internal prototype for broadcasting mDNS packet */
extern int avx_mdns_broadcast_source(const char *name, uint16_t port);

int main(void) {
    printf("\n=== OpenAVX Passive mDNS Discovery Tests ===\n\n");

    /* 1. Initialize openavx */
    printf("[*] 1. Initializing OpenAVX Context...\n");
    oavx_context_t *ctx = oavx_context_create();
    assert(ctx != NULL);

    /* 2. Create Finder */
    printf("[*] 2. Spawning Discovery Grid...\n");
    oavx_discovery_t *p_find = oavx_discovery_create(ctx, NULL);
    assert(p_find != NULL);

    /* Initially, no sources should be present */
    oavx_endpoint_t sources[32];
    size_t count = oavx_discovery_get_sources(p_find, sources, 32);
    printf("    [+] Initial sources count: %zu\n", count);

    /* 3. Give the background mDNS listener thread a moment to bind & join 224.0.0.251 */
    usleep(50000);

    /* 4. Simulate external LAN cameras broadcasting mDNS announcements and wait until both arrive */
    printf(
        "[*] 3. Broadcasting external mDNS announcements: \"STUDIO_CAMERA_1\" (7965) & \"ROBOTIC_PTZ_1\" (7968)...\n");
    for (int attempt = 0; attempt < 20; ++attempt) {
        if (attempt % 5 == 0) {
            int b1 = avx_mdns_broadcast_source("STUDIO_CAMERA_1", 7965);
            int b2 = avx_mdns_broadcast_source("ROBOTIC_PTZ_1", 7968);
            assert(b1 == 0 && b2 == 0);
        }
        oavx_discovery_wait(p_find, 150);
        count = oavx_discovery_get_sources(p_find, sources, 32);
        if (count >= 2) break;
    }
    assert(count >= 2);

    printf("    [+] Discovered %zu mDNS source(s) over LAN multicast:\n", count);
    bool found_cam1 = false;
    bool found_ptz1 = false;

    for (size_t i = 0; i < count; ++i) {
        printf("        [%zu] \"%s\" @ %s\n", i, sources[i].name, sources[i].address);
        if (strcmp(sources[i].name, "STUDIO_CAMERA_1") == 0) {
            found_cam1 = true;
            assert(strstr(sources[i].address, ":7965") != NULL);
        }
        if (strcmp(sources[i].name, "ROBOTIC_PTZ_1") == 0) {
            found_ptz1 = true;
            assert(strstr(sources[i].address, ":7968") != NULL);
        }
    }

    assert(found_cam1);
    assert(found_ptz1);
    printf("    [+] Successfully verified PTR name and SRV port resolution!\n");

    /* 6. Destroy Finder */
    printf("[*] 6. Tearing down discovery grid...\n");
    oavx_discovery_destroy(p_find);
    oavx_context_destroy(ctx);

    printf("\n[PASS] openavx_mdns_discovery_test\n\n");
    return 0;
}
