/*
 * SPDX-License-Identifier: AGPL-3.0-or-later WITH Classpath-exception-2.0
 * Copyright (c) 2026 Saif Mukhtar
 *
 * OpenAVX - Open Audio-Video eXchange
 * test/test_mdns_srv_port.c - mDNS SRV Port & Variable-Length Name Resolution Test
 */

#define _GNU_SOURCE
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "openavx.h"

extern int avx_mdns_broadcast_source(const char *name, uint16_t port);

typedef struct {
    const char *name;
    uint16_t port;
} mdns_case_t;

static const mdns_case_t k_cases[] = {
    {"GhostTX-OBS", 7960},                                              /* 11 chars -> PTR rd_len == 33 (0x0021) */
    {"A", 5961},                                                        /* 1 char */
    {"1234567890", 7961},                                               /* 10 chars */
    {"12345678901", 12345},                                             /* 11 chars -> PTR rd_len == 33 (0x0021) */
    {"123456789012", 8080},                                             /* 12 chars */
    {"NameWith!Bang", 9001},                                            /* contains '!' (0x21) */
    {"MaxLenStreamName_0123456789_ABCDEFGHIJKLMNOPQRSTUVWXYZ_01234567", 65000}, /* 63 chars */
};

int main(void) {
    oavx_context_t *ctx = oavx_context_create();
    assert(ctx != NULL);

    oavx_discovery_t *p_find = oavx_discovery_create(ctx, NULL);
    assert(p_find != NULL);

    usleep(50000);

    size_t n_cases = sizeof(k_cases) / sizeof(k_cases[0]);
    oavx_endpoint_t sources[64];
    size_t count = 0;

    for (int attempt = 0; attempt < 30; ++attempt) {
        if (attempt % 5 == 0) {
            for (size_t i = 0; i < n_cases; ++i) {
                int rc = avx_mdns_broadcast_source(k_cases[i].name, k_cases[i].port);
                assert(rc == 0);
            }
        }
        oavx_discovery_wait(p_find, 100);
        count = oavx_discovery_get_sources(p_find, sources, 64);

        size_t matched_names = 0;
        for (size_t i = 0; i < n_cases; ++i) {
            for (size_t s = 0; s < count; ++s) {
                if (strcmp(sources[s].name, k_cases[i].name) == 0) {
                    matched_names++;
                    break;
                }
            }
        }
        if (matched_names == n_cases) break;
    }

    int failures = 0;
    for (size_t i = 0; i < n_cases; ++i) {
        char expected_port[16];
        snprintf(expected_port, sizeof(expected_port), ":%u", k_cases[i].port);

        bool found = false;
        const char *actual_addr = "(not found)";
        for (size_t s = 0; s < count; ++s) {
            if (strcmp(sources[s].name, k_cases[i].name) == 0) {
                actual_addr = sources[s].address;
                if (strstr(sources[s].address, expected_port) != NULL) {
                    found = true;
                }
                break;
            }
        }
        printf("  %-64s expected %-6s actual %s -> %s\n", k_cases[i].name, expected_port, actual_addr,
               found ? "OK" : "MISMATCH");
        if (!found) failures++;
    }

    oavx_discovery_destroy(p_find);
    oavx_context_destroy(ctx);

    if (failures > 0) {
        printf("[FAIL] test_mdns_srv_port (%d mismatches)\n", failures);
        return 1;
    }
    printf("[PASS] test_mdns_srv_port\n");
    return 0;
}
