// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// vecload: a vector FMA load generator for the package-power (PPT) check (FINDINGS F-0001 item 3). Each thread runs
// independent chains of fused multiply-adds on the widest vectors the CPU offers (AVX-512, else AVX2+FMA), which is
// close to the highest sustained power a core draws. User space only; no kernel help.
//
// Usage: vecload [-t THREADS] [-i avx512|avx2] SECONDS
//   THREADS defaults to hw.logicalcpu. SECONDS is capped at 120 (bench rule: short load runs).
//   Prints "isa=<isa> threads=<n> seconds=<s> gflops=<total double-precision GFLOP/s> bounded=<1 if the map stayed finite>".

#include <immintrin.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/sysctl.h>
#include <unistd.h>
#include <x86intrin.h>

enum { kMaxThreads = 256, kChains = 12, kInner = 1000000 };

static int sysctlInt(const char *name) {
	int v = 0;
	size_t len = sizeof(v);
	if (sysctlbyname(name, &v, &len, NULL, 0) != 0)
		return 0;
	return v;
}

static uint64_t tscHz(void) {
	uint64_t hz = 0;
	size_t len = sizeof(hz);
	if (sysctlbyname("machdep.tsc.frequency", &hz, &len, NULL, 0) != 0)
		return 0;
	return hz;
}

typedef struct {
	int avx512;
	uint64_t deadlineTicks;  // TSC ticks from start
	uint64_t start;
	uint64_t fmas;           // vector FMAs retired by this thread
	double sink;
	char pad[64];
} Worker;

// Each chain iterates the quadratic map x <- x * x + C with C = -1.9: chaotic, so the operands' mantissa bits keep
// toggling (data-dependent switching power, which a chain that converges to a constant would not draw), and bounded,
// since [-b, b] with b = (1 + sqrt(1 - 4C)) / 2 (about 1.966) maps into itself. No overflow, underflow or denormals.
#define C (-1.9)

__attribute__((target("avx512f"))) static void run512(Worker *w) {
	__m512d acc[kChains];
	const __m512d c = _mm512_set1_pd(C);
	for (int i = 0; i < kChains; i++)
		acc[i] = _mm512_set_pd(0.11 + i * 1e-3, 0.23, 0.37, 0.41, 0.53, 0.67, 0.71, 0.83);
	uint64_t fmas = 0;
	while (__rdtsc() - w->start < w->deadlineTicks) {
		for (int n = 0; n < kInner / kChains; n++) {
			for (int i = 0; i < kChains; i++)
				acc[i] = _mm512_fmadd_pd(acc[i], acc[i], c);
			__asm__ volatile("" : "+v"(acc[0]), "+v"(acc[1]), "+v"(acc[2]), "+v"(acc[3]), "+v"(acc[4]),
			                 "+v"(acc[5]), "+v"(acc[6]), "+v"(acc[7]), "+v"(acc[8]), "+v"(acc[9]), "+v"(acc[10]),
			                 "+v"(acc[11]));
		}
		fmas += (uint64_t)(kInner / kChains) * kChains;
	}
	double s = 0;
	for (int i = 0; i < kChains; i++)
		s += _mm512_reduce_add_pd(acc[i]);
	w->fmas = fmas;
	w->sink = s;
}

__attribute__((target("avx2,fma"))) static void run256(Worker *w) {
	__m256d acc[kChains];
	const __m256d c = _mm256_set1_pd(C);
	for (int i = 0; i < kChains; i++)
		acc[i] = _mm256_set_pd(0.11 + i * 1e-3, 0.37, 0.53, 0.71);
	uint64_t fmas = 0;
	while (__rdtsc() - w->start < w->deadlineTicks) {
		for (int n = 0; n < kInner / kChains; n++) {
			for (int i = 0; i < kChains; i++)
				acc[i] = _mm256_fmadd_pd(acc[i], acc[i], c);
			__asm__ volatile("" : "+x"(acc[0]), "+x"(acc[1]), "+x"(acc[2]), "+x"(acc[3]), "+x"(acc[4]),
			                 "+x"(acc[5]), "+x"(acc[6]), "+x"(acc[7]), "+x"(acc[8]), "+x"(acc[9]), "+x"(acc[10]),
			                 "+x"(acc[11]));
		}
		fmas += (uint64_t)(kInner / kChains) * kChains;
	}
	double s = 0;
	double lanes[4];
	for (int i = 0; i < kChains; i++) {
		_mm256_storeu_pd(lanes, acc[i]);
		s += lanes[0] + lanes[1] + lanes[2] + lanes[3];
	}
	w->fmas = fmas;
	w->sink = s;
}

static void *threadMain(void *arg) {
	Worker *w = arg;
	if (w->avx512)
		run512(w);
	else
		run256(w);
	return NULL;
}

static void usage(const char *argv0) {
	fprintf(stderr, "usage: %s [-t THREADS] [-i avx512|avx2] SECONDS (max 120)\n", argv0);
	exit(2);
}

int main(int argc, char **argv) {
	int threads = sysctlInt("hw.logicalcpu");
	int haveAvx512 = sysctlInt("hw.optional.avx512f");
	int haveAvx2 = sysctlInt("hw.optional.avx2_0") && sysctlInt("hw.optional.fma");
	int avx512 = haveAvx512;
	int opt;
	while ((opt = getopt(argc, argv, "t:i:")) != -1) {
		if (opt == 't')
			threads = atoi(optarg);
		else if (opt == 'i' && !strcmp(optarg, "avx512"))
			avx512 = 1;
		else if (opt == 'i' && !strcmp(optarg, "avx2"))
			avx512 = 0;
		else
			usage(argv[0]);
	}
	if (optind != argc - 1)
		usage(argv[0]);
	double seconds = atof(argv[optind]);
	uint64_t hz = tscHz();
	if (seconds <= 0 || seconds > 120 || threads < 1 || threads > kMaxThreads || hz == 0)
		usage(argv[0]);
	if ((avx512 && !haveAvx512) || (!avx512 && !haveAvx2)) {
		fprintf(stderr, "vecload: the CPU (as macOS reports it) lacks %s\n", avx512 ? "AVX-512F" : "AVX2+FMA");
		return 2;
	}

	static Worker workers[kMaxThreads];
	static pthread_t tids[kMaxThreads];
	uint64_t start = __rdtsc();
	for (int i = 0; i < threads; i++) {
		workers[i].avx512 = avx512;
		workers[i].deadlineTicks = (uint64_t)(seconds * (double)hz);
		workers[i].start = start;
		if (pthread_create(&tids[i], NULL, threadMain, &workers[i]) != 0) {
			fprintf(stderr, "vecload: pthread_create failed at thread %d\n", i);
			return 1;
		}
	}
	uint64_t fmas = 0;
	double sink = 0;
	for (int i = 0; i < threads; i++) {
		pthread_join(tids[i], NULL);
		fmas += workers[i].fmas;
		sink += workers[i].sink;
	}
	double elapsed = (double)(__rdtsc() - start) / (double)hz;
	double flopsPerFma = avx512 ? 16.0 : 8.0;  // doubles per vector x 2 (multiply + add)
	printf("isa=%s threads=%d seconds=%.1f gflops=%.1f bounded=%d\n", avx512 ? "avx512" : "avx2", threads, elapsed,
	       (double)fmas * flopsPerFma / elapsed / 1e9,
	       sink == sink && sink > -1e9 && sink < 1e9);
	return 0;
}
