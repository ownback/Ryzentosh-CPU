// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// The few machine facilities the kext needs: CPUID, a fault-safe RDMSR, a monotonic clock and logging.

#pragma once

#include <stdint.h>
#include <os/log.h>
#include <kern/clock.h>
#include <mach/mach_time.h>

#include "../model/CpuIdentity.h"

// xnu's RDMSR with #GP recovery (osfmk/i386/proc_reg.h, exported to kexts through com.apple.kpi.unsupported, as
// VirtualSMC's SMCProcessor uses it). Returns 0 on success.
extern "C" int rdmsr_carefully(uint32_t msr, uint32_t *lo, uint32_t *hi);

#define RCPU_LOG(fmt, ...) os_log(OS_LOG_DEFAULT, "RyzentoshCPU: " fmt, ##__VA_ARGS__)

namespace RyzentoshCPUPlatform {

inline void cpuid(uint32_t leaf, uint32_t subleaf, uint32_t &a, uint32_t &b, uint32_t &c, uint32_t &d) {
	asm volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(leaf), "c"(subleaf));
}

// EDX of a leaf, or 0 when the leaf is above the maximum the CPU reports (so an absent feature reads as absent).
inline uint32_t cpuidEdx(uint32_t leaf) {
	uint32_t a, b, c, d;
	cpuid(leaf & 0x80000000u, 0, a, b, c, d);
	if (a < leaf)
		return 0;
	cpuid(leaf, 0, a, b, c, d);
	return d;
}

inline RyzentoshCPUModel::CpuIdentity identifyCpu() {
	uint32_t a, b, c, d, eax1, unused;
	cpuid(0, 0, a, b, c, d);
	cpuid(1, 0, eax1, unused, unused, unused);
	return RyzentoshCPUModel::decodeCpuIdentity(b, c, d, eax1);
}

inline bool readMsrSafely(uint32_t msr, uint64_t &value) {
	uint32_t lo = 0, hi = 0;
	if (rdmsr_carefully(msr, &lo, &hi) != 0)
		return false;
	value = (static_cast<uint64_t>(hi) << 32) | lo;
	return true;
}

inline uint64_t nowNs() {
	uint64_t ns = 0;
	absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
	return ns;
}

struct Clocks {
	uint64_t nowNs;     // mach_absolute_time: stops while the system sleeps (x86)
	uint64_t asleepNs;  // mach_continuous_time - mach_absolute_time: the total time asleep so far
	bool reliable;      // asleepNs is within 1 ms; otherwise the caller must not use it
};

// Both clocks, read close together. continuous - absolute only changes across a sleep, but reading the two clocks
// isn't atomic: a pair read further apart than 1 ms is retried (twice), so the error stays far below the power meter's
// sleep tolerance. Should all three tries be preempted, the pair is marked unreliable and the caller skips the power
// sample (a sample with a wrong asleep total would cost two re-baselines).
inline Clocks readClocks() {
	uint64_t a1 = 0, c = 0, a2 = 0, spanNs = 0;
	for (int i = 0; i < 3; i++) {
		a1 = mach_absolute_time();
		c = mach_continuous_time();
		a2 = mach_absolute_time();
		absolutetime_to_nanoseconds(a2 - a1, &spanNs);
		if (spanNs <= 1000ULL * 1000)
			break;
	}
	Clocks k {0, 0, spanNs <= 1000ULL * 1000};
	absolutetime_to_nanoseconds(a1, &k.nowNs);
	absolutetime_to_nanoseconds(c > a1 ? c - a1 : 0, &k.asleepNs);
	return k;
}

} // namespace RyzentoshCPUPlatform
