/* Host-only microbenchmark for the research branch NEXT scalar codec.
 * Supply <next/core> from that branch via -I and link its titan.c.
 * The build and limitations are in docs/TRANSPORT-TRADEOFF.md. */
#include <stdio.h>
#include <string.h>
#include <time.h>
#include "titan.h"

enum { K = 32, S = 1400, R = 8, N = 128 };
static tn_gf gf;
static uint8_t symbols[(K + R) * S], original[K * S], pkt[TN_PACKET_HEADER + S];
static uint8_t scratch[2 * R * R + R * S], valid[K + R];
static volatile uint32_t check;

static int roundtrip(unsigned r) {
    /* Erase r distinct data rows, leaving exactly k inputs. */
    memcpy(symbols, original, K * S);
    if (tn_fec_encode(&gf, K, r, S, original, symbols + K * S)) return 1;
    memset(valid, 1, sizeof(valid));
    for (unsigned j = 0; j < r; j++) {
        valid[j * 3] = 0;
        memset(symbols + j * 3 * S, 0, S);
    }
    return tn_fec_recover(&gf, K, r, S, symbols, valid, scratch, sizeof(scratch)) != (int)r
        || memcmp(symbols, original, K * S);
}

static int measure(unsigned r, int pack) {
    tn_packet h = {.session=1, .image_tag=2, .k=K, .r=(uint16_t)r, .length=S};
    clock_t begin = clock();
    for (unsigned i = 0; i < N; i++) {
        if (tn_fec_encode(&gf, K, r, S, symbols, symbols + K * S)) return 1;
        h.block = i;
        if (pack) for (unsigned j = 0; j < K+r; j++) {
            h.symbol = (uint16_t)j;
            if (tn_pack(pkt, sizeof(pkt), &h, symbols + j*S) != (int)sizeof(pkt)) return 1;
            check += pkt[44];
        }
        if (r) check += symbols[K*S+i];
    }
    clock_t end = clock();
    if (begin == (clock_t)-1 || end <= begin) return 1;
    double mbps = (double)K * S * N * 8 / 1e6 * CLOCKS_PER_SEC / (double)(end - begin);
    printf("host-scalar K=%d R=%u pack=%d useful-Mbit-per-CPU-second=%.3f\n", K,r,pack,mbps);
    return 0;
}

int main(int argc, char **argv) {
    tn_gf_init(&gf);
    uint32_t state = 20261220;
    for (unsigned n = 0; n < sizeof(original); n++) {
        state = state * 1664525u + 1013904223u;
        original[n] = (uint8_t)(state >> 24);
    }
    if (roundtrip(1) || roundtrip(8)) return 1;
    if (argc == 2 && !strcmp(argv[1], "--fixture")) {
        tn_packet h = {.session=1, .image_tag=2, .k=K, .r=R};
        for (unsigned i = 1; i <= S + K + R; i++) {
            h.block = i;
            h.length = (uint16_t)(i <= S ? i : S);
            h.symbol = (uint16_t)((i - 1) % (K + R));
            int n = tn_pack(pkt, sizeof(pkt), &h, symbols + S*h.symbol);
            if (n != (int)(TN_PACKET_HEADER + h.length) || fwrite(pkt, 1, n, stdout)!=(size_t)n)
                return 1;
        }
        return 0;
    }
    for (int trial = 0; trial < 5; trial++)
        if (measure(1,0) || measure(8,0) || measure(0,1) ||
            measure(1,1) || measure(8,1)) return 1;
    printf("recovery-1-and-8=ok accumulator=%u\n", (unsigned)check);
    return 0;
}
