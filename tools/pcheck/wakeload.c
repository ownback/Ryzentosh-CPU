// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// wakeload: a wake-heavy throughput benchmark for the C-state check C10 (ADR-0002 §8). Each thread loops: sleep 1 ms
// with mach_wait_until, wake, then do one fixed unit of integer work (a few microseconds, far below the 1 ms sleep).
// The CPUs go idle between wakes, so the idle-state choice (B1 against C1 only) shows in iterations per second, and
// in package power when run next to b0-measure.sh. b0-measure.sh idle takes 30 s of settle then 120 s of samples
// (about 150 s plus its compile), so start wakeload first with a longer run and let b0-measure finish inside it:
//   tools/pcheck/wakeload -t 24 180 > wakeload.out &  tools/pcheck/b0-measure.sh idle > b0.out; wait
// The mean power b0-measure reports is then the power under the wake-heavy load; the iteration rate is wakeload's.
// Compare the two builds on the same SECONDS and THREADS; the work per iteration is identical and deterministic.
//
// Usage: wakeload [-t THREADS] [SECONDS]
//   THREADS defaults to 24 (1..256). SECONDS defaults to 120 (1..600).
//   Prints "threads=<n> seconds=<elapsed> iterations=<total> iter_per_s=<rate> thread_min=<n> thread_max=<n>
//   wakes=<total successful waits> errors=<failed waits>".

#include <errno.h>
#include <mach/mach_time.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { kMaxThreads = 256, kDefaultThreads = 24, kDefaultSeconds = 120, kMaxSeconds = 600, kWorkRounds = 2000 };

// One per thread, a cache line apart so the counters don't share lines.
typedef struct {
	uint64_t iterations;
	uint64_t wakes;
	uint64_t errors;
	uint64_t sink;
	char pad[32];
} __attribute__((aligned(64))) Slot;

static Slot gSlots[kMaxThreads];
static uint64_t gEnd, gSleepTicks;

// The fixed unit of work: an xorshift-multiply mix, kWorkRounds times, dependent so it can't be vectorised away.
static uint64_t work(uint64_t x) {
	for (int i = 0; i < kWorkRounds; i++) {
		x ^= x >> 13;
		x *= 0x9E3779B97F4A7C15ULL;
		x += (uint64_t)i;
	}
	return x;
}

static void *worker(void *arg) {
	Slot *s = arg;
	uint64_t x = (uint64_t)(s - gSlots) + 1;
	while (mach_absolute_time() < gEnd) {
		if (mach_wait_until(mach_absolute_time() + gSleepTicks) != KERN_SUCCESS) {
			s->errors++;
			continue;
		}
		s->wakes++;
		x = work(x);
		s->iterations++;
	}
	s->sink = x;
	return NULL;
}

static int usage(void) {
	fprintf(stderr, "usage: wakeload [-t THREADS] [SECONDS]\n");
	return 2;
}

static long parseNumber(const char *s, long lo, long hi) {
	char *end = NULL;
	errno = 0;
	long v = strtol(s, &end, 10);
	if (errno != 0 || end == s || *end != '\0' || v < lo || v > hi)
		return -1;
	return v;
}

int main(int argc, char **argv) {
	long threads = kDefaultThreads, seconds = kDefaultSeconds;
	int haveSeconds = 0;
	for (int i = 1; i < argc; i++) {
		if (strcmp(argv[i], "-t") == 0) {
			if (i + 1 >= argc || (threads = parseNumber(argv[++i], 1, kMaxThreads)) < 0)
				return usage();
		} else if (!haveSeconds && (seconds = parseNumber(argv[i], 1, kMaxSeconds)) > 0) {
			haveSeconds = 1;
		} else {
			return usage();
		}
	}

	mach_timebase_info_data_t tb;
	if (mach_timebase_info(&tb) != KERN_SUCCESS || tb.numer == 0 || tb.denom == 0) {
		fprintf(stderr, "wakeload: mach_timebase_info failed\n");
		return 2;
	}
	gSleepTicks = 1000000ULL * tb.denom / tb.numer; // 1 ms
	uint64_t start = mach_absolute_time();
	gEnd = start + (uint64_t)seconds * 1000000000ULL * tb.denom / tb.numer;

	pthread_t tid[kMaxThreads];
	long started = 0;
	for (long i = 0; i < threads; i++) {
		if (pthread_create(&tid[i], NULL, worker, &gSlots[i]) != 0) {
			fprintf(stderr, "wakeload: pthread_create failed after %ld threads\n", i);
			break;
		}
		started++;
	}
	for (long i = 0; i < started; i++)
		pthread_join(tid[i], NULL);
	if (started != threads)
		return 1;

	double elapsed = (double)((mach_absolute_time() - start) * tb.numer / tb.denom) / 1e9;
	uint64_t total = 0, wakes = 0, errors = 0, lo = UINT64_MAX, hi = 0, sinks = 0;
	for (long i = 0; i < threads; i++) {
		total += gSlots[i].iterations;
		wakes += gSlots[i].wakes;
		errors += gSlots[i].errors;
		sinks ^= gSlots[i].sink;
		if (gSlots[i].iterations < lo)
			lo = gSlots[i].iterations;
		if (gSlots[i].iterations > hi)
			hi = gSlots[i].iterations;
	}
	printf("threads=%ld seconds=%.2f iterations=%llu iter_per_s=%.0f thread_min=%llu thread_max=%llu wakes=%llu "
	       "errors=%llu sink=%llu\n",
	       threads, elapsed, (unsigned long long)total, (double)total / elapsed, (unsigned long long)lo,
	       (unsigned long long)hi, (unsigned long long)wakes, (unsigned long long)errors,
	       (unsigned long long)(sinks & 1));
	return errors == 0 ? 0 : 1;
}
