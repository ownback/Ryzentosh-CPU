// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Illia Haidai (amdhv, from RyzenHV); modifications (c) 2026 Ryzentosh-CPU contributors
//
// When a run stops for time: the run_until deadline and the client's VMX-preemption timer, both reported as exit 52
// (ADR-0004 §4.8 "Preemption timer and run_until deadlines"; ruling 5 on the M2b checkpoint, PR CPU#14; criterion 4).
// Pure logic, host-testable, kernel-safe. The earliest-stop rule is amdhv policy/RunDeadline.hpp's (stopTime,
// expired) @ 627b9f1 (PROVENANCE.md); the timer conversion and the verdicts are new.
//
// Time is mach_absolute_time, which counts nanoseconds on x86. The advertised timer counts at the TSC frequency >> 5
// (HvVcpuIf.h, MISC bits 4:0). One run trap computes both stops once:
//  - run_until's deadline (HV_DEADLINE_FOREVER, ~0: none; hv_vcpu_run has none);
//  - the timer, when pin-based bit 6 ("activate VMX-preemption timer") is set: now + the slot's value in timer ticks.
//    A value of 0 stops before the guest runs an instruction, as on VMX.
// The run loop's thread_call is armed at the earlier one; when it fires, or after any exit, hvRunStopCheck decides:
// the timer expired -> exit 52; the deadline passed -> exit 52; else the guest resumes (a stale callout from an earlier
// run can't end this one early). With exit control bit 22 ("save VMX-preemption timer value") the remaining ticks go
// back into the slot at every exit to user space. Design, not RE: the timer runs from the run trap, not from each
// re-entry after an exit the kernel resolved (VMX reloads it at every entry; the kernel resolves few exits).
// No 128-bit arithmetic (it would import a compiler helper into the kext).

#pragma once

#include <stdint.h>

namespace RyzentoshCPUModel {

constexpr uint64_t kHvDeadlineForever = ~0ull;
constexpr uint32_t kVmxPinPreemptionTimer = 1u << 6;
constexpr uint32_t kVmxExitSaveTimer = 1u << 22;

// ticks of the advertised timer (TSC >> 5) <-> nanoseconds, saturating; tscHz 0 gives kHvDeadlineForever / 0.
uint64_t hvTimerTicksToNs(uint64_t ticks, uint64_t tscHz);
uint64_t hvNsToTimerTicks(uint64_t ns, uint64_t tscHz);

struct HvRunStop {
	uint64_t deadline;   // absolute; kHvDeadlineForever: none
	uint64_t timerAt;    // absolute; kHvDeadlineForever: no timer
};

// until: run_until (its deadline counts) or run. pin: the pin-based controls; timerValue: slot 56.
HvRunStop hvRunStopPlan(bool until, uint64_t deadline, uint32_t pin, uint64_t timerValue, uint64_t now,
                        uint64_t tscHz);
// When to fire the thread_call (kHvDeadlineForever: don't arm).
uint64_t hvRunStopArmAt(const HvRunStop &stop);

enum class HvStopVerdict : uint8_t { Run, TimerExpired, DeadlineExpired };
HvStopVerdict hvRunStopCheck(const HvRunStop &stop, uint64_t now);
// The timer's remaining ticks for slot 56 (0 once it expired).
uint64_t hvRunStopTimerLeft(const HvRunStop &stop, uint64_t now, uint64_t tscHz);

} // namespace RyzentoshCPUModel
