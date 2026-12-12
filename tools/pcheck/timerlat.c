// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// timerlat: timer lateness at idle, for the C-state check C8 (ADR-0002 §8). For each interval, N times: take a
// deadline INTERVAL after now, sleep to it with mach_wait_until, and record how far past the deadline the thread
// woke. A deep idle state shows up as a longer tail (p99, max) than C1 alone. One thread, no pinning, default QoS;
// run it with the machine otherwise idle. On macOS a default-QoS timer gets coalescing leeway (about 40% of the
// interval on the dev install), which hides the idle-exit latency; --rt puts the thread under the real-time
// THREAD_TIME_CONSTRAINT_POLICY (period = constraint = the interval, 50 us of computation, preemptible), which gets
// no leeway, so the exit latency shows directly. If the kernel refuses the policy, timerlat exits 1.
//
// Usage: timerlat [--csv] [--rt] [-n SAMPLES] [INTERVAL_MS ...]
//   SAMPLES defaults to 10000 (1..10000000). Intervals are whole milliseconds (1..1000), default 1 2 5 10.
//   Default output, one line per interval:
//     "interval_ms=<ms> n=<n> p50_us=<> p99_us=<> max_us=<> mean_us=<> early=<wakes before the deadline, counted as 0>"
//     (with --rt each line ends in " rt=1")
//   --csv prints the same as a header line and comma separated rows. Percentiles are nearest-rank.

#include <errno.h>
#include <limits.h>
#include <mach/mach.h>
#include <mach/mach_time.h>
#include <mach/thread_policy.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { kMaxIntervals = 16, kDefaultSamples = 10000, kMaxSamples = 10000000 };

static int usage(void) {
	fprintf(stderr, "usage: timerlat [--csv] [--rt] [-n SAMPLES] [INTERVAL_MS ...]\n");
	return 2;
}

// A whole number in [lo, hi], or -1.
static long parseNumber(const char *s, long lo, long hi) {
	char *end = NULL;
	errno = 0;
	long v = strtol(s, &end, 10);
	if (errno != 0 || end == s || *end != '\0' || v < lo || v > hi)
		return -1;
	return v;
}

// Real-time class for this thread, sized for one interval (absolute-time ticks). Computation 50 us.
static int setRealtime(uint64_t intervalTicks, uint64_t computeTicks) {
	thread_time_constraint_policy_data_t p;
	p.period = (uint32_t)intervalTicks;
	p.computation = (uint32_t)computeTicks;
	p.constraint = (uint32_t)intervalTicks;
	p.preemptible = 1;
	kern_return_t kr = thread_policy_set(mach_thread_self(), THREAD_TIME_CONSTRAINT_POLICY, (thread_policy_t)&p,
	                                     THREAD_TIME_CONSTRAINT_POLICY_COUNT);
	if (kr != KERN_SUCCESS)
		fprintf(stderr, "timerlat: thread_policy_set(THREAD_TIME_CONSTRAINT_POLICY) refused (%d)\n", (int)kr);
	return kr == KERN_SUCCESS ? 0 : -1;
}

static int cmpU64(const void *a, const void *b) {
	uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;
	return x < y ? -1 : x > y;
}

// Nearest-rank percentile of a sorted array.
static uint64_t percentile(const uint64_t *sorted, long n, int pct) {
	long rank = (n * pct + 99) / 100; // ceil(n * pct / 100), 1-based
	if (rank < 1)
		rank = 1;
	return sorted[rank - 1];
}

int main(int argc, char **argv) {
	int csv = 0, rt = 0;
	long samples = kDefaultSamples;
	long intervals[kMaxIntervals];
	int nIntervals = 0;
	for (int i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--csv") == 0) {
			csv = 1;
		} else if (strcmp(argv[i], "--rt") == 0) {
			rt = 1;
		} else if (strcmp(argv[i], "-n") == 0) {
			if (i + 1 >= argc || (samples = parseNumber(argv[++i], 1, kMaxSamples)) < 0)
				return usage();
		} else {
			long ms = parseNumber(argv[i], 1, 1000);
			if (ms < 0 || nIntervals >= kMaxIntervals)
				return usage();
			intervals[nIntervals++] = ms;
		}
	}
	if (nIntervals == 0) {
		static const long kDefault[] = {1, 2, 5, 10};
		for (int i = 0; i < 4; i++)
			intervals[nIntervals++] = kDefault[i];
	}

	mach_timebase_info_data_t tb;
	if (mach_timebase_info(&tb) != KERN_SUCCESS || tb.numer == 0 || tb.denom == 0) {
		fprintf(stderr, "timerlat: mach_timebase_info failed\n");
		return 2;
	}
	uint64_t *lateNs = malloc((size_t)samples * sizeof(uint64_t));
	if (lateNs == NULL) {
		fprintf(stderr, "timerlat: out of memory\n");
		return 2;
	}

	if (csv)
		printf("interval_ms,n,p50_us,p99_us,max_us,mean_us,early\n");
	for (int k = 0; k < nIntervals; k++) {
		// Interval in absolute-time ticks: ns * denom / numer (ns <= 1e9, so this cannot overflow).
		uint64_t ticks = (uint64_t)intervals[k] * 1000000ULL * tb.denom / tb.numer;
		long early = 0;
		if (rt && setRealtime(ticks, 50000ULL * tb.denom / tb.numer) != 0) {
			free(lateNs);
			return 1;
		}
		for (long i = 0; i < samples; i++) {
			uint64_t deadline = mach_absolute_time() + ticks;
			kern_return_t kr = mach_wait_until(deadline);
			uint64_t now = mach_absolute_time();
			if (kr != KERN_SUCCESS) {
				fprintf(stderr, "timerlat: mach_wait_until failed (%d)\n", (int)kr);
				free(lateNs);
				return 1;
			}
			if (now < deadline) {
				early++;
				lateNs[i] = 0;
			} else {
				lateNs[i] = (now - deadline) * tb.numer / tb.denom;
			}
		}
		long double sum = 0;
		for (long i = 0; i < samples; i++)
			sum += (long double)lateNs[i];
		qsort(lateNs, (size_t)samples, sizeof(uint64_t), cmpU64);
		double p50 = (double)percentile(lateNs, samples, 50) / 1e3;
		double p99 = (double)percentile(lateNs, samples, 99) / 1e3;
		double max = (double)lateNs[samples - 1] / 1e3;
		double mean = (double)(sum / (long double)samples) / 1e3;
		if (csv)
			printf("%ld,%ld,%.1f,%.1f,%.1f,%.1f,%ld\n", intervals[k], samples, p50, p99, max, mean, early);
		else
			printf("interval_ms=%ld n=%ld p50_us=%.1f p99_us=%.1f max_us=%.1f mean_us=%.1f early=%ld%s\n", intervals[k],
			       samples, p50, p99, max, mean, early, rt ? " rt=1" : "");
		fflush(stdout);
	}
	free(lateNs);
	return 0;
}
