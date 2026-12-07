// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// Package power from the AMD RAPL energy counter. Pure logic: no IOKit, no MSR access, integer arithmetic only
// (kernel code here avoids floating point), host-testable.
//
// Facts (AMD PPR for family 19h; Linux arch/x86/include/asm/msr-index.h and arch/x86/events/rapl.c, studied only):
//  - MSR C001_0299 RAPL_PWR_UNIT: bits 12:8 = ESU, the energy status unit: one counter step is 1 / 2^ESU joule.
//  - MSR C001_029B PKG_ENERGY_STAT: bits 31:0 = total package energy consumed, in ESU steps. It counts up and wraps
//    at 2^32. It is package-wide, so any core can read it.
//  - CPUID Fn8000_0007 EDX[14] advertises the RAPL interface.
//
// Power is the energy delta over the time delta between two samples. The meter defines what happens with every
// sample that can't give a trustworthy value (see Outcome), so a counter that resets across sleep or reads back
// nonsense never turns into an absurd power figure.

#pragma once

#include <stdint.h>

namespace RyzentoshCPUModel {

constexpr uint32_t kMsrRaplPowerUnit   = 0xC0010299;
constexpr uint32_t kMsrPkgEnergyStatus = 0xC001029B;

// The ESU field of RAPL_PWR_UNIT. Returns 0 when the field is zero (the MSR isn't implemented as documented).
uint32_t energyStatusUnit(uint64_t raplPowerUnitMsr);

// CPUID Fn8000_0007 EDX[14].
constexpr bool cpuidHasRapl(uint32_t edx80000007) { return (edx80000007 >> 14) & 1; }

class PackagePowerMeter {
public:
	// Samples closer together than this don't update the value: the counter's own update granularity (about 1 ms)
	// would dominate. The baseline is kept, so the next sample covers a longer window.
	static constexpr uint64_t kMinWindowNs       = 100ULL * 1000 * 1000;
	// No desktop package draws this much. A larger computed value means the counter reset or misread.
	static constexpr uint64_t kMaxPlausibleMilliW = 1000ULL * 1000;
	// Upper bound for the wrap-safe window, whatever the ESU says.
	static constexpr uint64_t kMaxWindowCapNs     = 600ULL * 1000 * 1000 * 1000;
	// A change in the asleep-time total larger than this means the system slept since the baseline. Real sleeps last
	// seconds; the caller's reading error is far below this.
	static constexpr uint64_t kSleepToleranceNs   = 10ULL * 1000 * 1000;

	enum class Outcome {
		NotConfigured, // configure() hasn't succeeded
		Baseline,      // first sample, a re-baseline after a gap longer than the wrap-safe window, or after a sleep
		TooSoon,       // window shorter than kMinWindowNs; nothing changed
		Updated,       // a new value is available
		Rejected,      // implausible delta (counter reset or misread); re-baselined, the old value stays
	};

	// Takes the RAPL_PWR_UNIT MSR value. Returns false (and leaves the meter unconfigured) if ESU is 0, or so large
	// (> 25) that the counter could wrap within kMinWindowNs at kMaxPlausibleMilliW.
	bool configure(uint64_t raplPowerUnitMsr);

	// nowNs: a monotonic clock that stops during sleep (mach_absolute_time on x86). asleepNs: the total time the system
	// has been asleep so far (mach_continuous_time - mach_absolute_time). If it changed since the baseline, the system
	// slept inside the window: the energy counter's value across sleep isn't defined (it may have reset, possibly to a
	// value above the baseline) and nowNs didn't see the sleep, so the window is dropped together with the old value
	// (a re-baseline; hasValue() is false until the next window). This needs no sleep/wake notification. A sample taken
	// before the kernel has accounted a sleep isn't caught here, but the next one is (ADR-0001 §4 "Sleep").
	Outcome sample(uint32_t energyRaw, uint64_t nowNs, uint64_t asleepNs = 0);

	// The counter couldn't be read: forget the baseline and the value (no frozen reading). Stays configured; the next
	// successful sample is a fresh baseline.
	void drop() { haveBaseline_ = false; hasValue_ = false; milliwatts_ = 0; }

	bool configured() const { return esu_ != 0; }
	bool hasValue() const { return hasValue_; }
	uint64_t milliwatts() const { return milliwatts_; }
	// The longest sample spacing for which a 32-bit wrap can't be mistaken for a smaller delta at kMaxPlausibleMilliW.
	uint64_t maxWindowNs() const { return maxWindowNs_; }

private:
	uint32_t esu_ {0};
	uint64_t maxWindowNs_ {0};
	bool haveBaseline_ {false};
	uint32_t baseRaw_ {0};
	uint64_t baseNs_ {0};
	uint64_t baseAsleepNs_ {0};
	bool hasValue_ {false};
	uint64_t milliwatts_ {0};
};

} // namespace RyzentoshCPUModel
