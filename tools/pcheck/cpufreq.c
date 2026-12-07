// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// cpufreq: effective core clock from user space, no kernel help. A chain of dependent 64-bit ADDs retires at one per
// core cycle on Zen (latency 1), so cycles = number of ADDs; the TSC (constant rate, machdep.tsc.frequency) times it.
// Effective MHz = ADDs / TSC ticks * TSC MHz. Also a pure-ALU load generator for the P5 check.
//
// Usage: cpufreq SECONDS   Spins for about SECONDS, prints "mhz=<effective MHz> tsc_mhz=<TSC MHz>".

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/sysctl.h>
#include <x86intrin.h>

static uint64_t tscHz(void) {
	uint64_t hz = 0;
	size_t len = sizeof(hz);
	if (sysctlbyname("machdep.tsc.frequency", &hz, &len, NULL, 0) != 0)
		return 0;
	return hz;
}

// 100 dependent adds per iteration; the loop counter runs in parallel and is off the critical path.
static uint64_t chain(uint64_t iterations, uint64_t x) {
	uint64_t one = 1;
	__asm__ volatile(
	    "1:\n"
#define A10 "add %[one], %[x]\n add %[one], %[x]\n add %[one], %[x]\n add %[one], %[x]\n add %[one], %[x]\n" \
            "add %[one], %[x]\n add %[one], %[x]\n add %[one], %[x]\n add %[one], %[x]\n add %[one], %[x]\n"
	    A10 A10 A10 A10 A10 A10 A10 A10 A10 A10
#undef A10
	    "dec %[it]\n jnz 1b\n"
	    : [x] "+r"(x), [it] "+r"(iterations)
	    : [one] "r"(one)
	    : "cc");
	return x;
}

int main(int argc, char **argv) {
	double seconds = argc > 1 ? atof(argv[1]) : 5.0;
	uint64_t hz = tscHz();
	if (hz == 0 || seconds <= 0) {
		fprintf(stderr, "cpufreq: no TSC frequency or bad duration\n");
		return 2;
	}
	uint64_t deadline = (uint64_t)(seconds * (double)hz);
	uint64_t adds = 0, ticks = 0, sink = 0;
	uint64_t start = __rdtsc();
	// 1M iterations = 100M adds per slice (about 20 ms at 5 GHz).
	while (ticks < deadline) {
		sink = chain(1000000, sink);
		adds += 100000000ULL;
		ticks = __rdtsc() - start;
	}
	printf("mhz=%.0f tsc_mhz=%.0f sink=%llu\n", (double)adds / (double)ticks * (double)hz / 1e6, (double)hz / 1e6,
	       (unsigned long long)(sink & 1));
	return 0;
}
