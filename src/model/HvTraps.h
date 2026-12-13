// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// The shape of RyzentoshCPUHV's trap tables and the check every trap makes on its target before its handler runs
// (docs/LLMs/decisions/ADR-0004-hvf-svm-backend.md §4.2, §4.3; docs/LLMs/re/A0-applehv-hvf-abi.md Q1). Pure logic,
// host-testable, kernel-safe.
//
// Facts:
//  - AppleHV registers 14 task and 14 thread traps (A0 Q1). xnu's hv_task_trap/hv_thread_trap return
//    KERN_INVALID_ARGUMENT for an index >= the registered count, else call traps[index](target, arg), where target is
//    the task's or thread's hv target and may be NULL: the backend must check (A1 RE note, kernel plumbing).
//  - Task trap 0 (vm_create) runs with a NULL target: there is no VM yet. Its policy and its one-VM-per-task rule
//    are vm_create's own (§4.12), not this check.
//  - A NULL target answers HV_NO_DEVICE in the rows A0 records: task traps 1 (vm_destroy), 4 (vm_map, step a of
//    §4.3) and 12 (vcpu_create), and thread trap 13 (vcpu_request: HV_NO_DEVICE before any copyin when the target
//    isn't an APIC vCPU, RE addendum O13), and thread traps 3, 4 and 10 (the MSR traps, PR-stage RE 2 item 2). The other
//    rows' answer isn't recorded (ADR-0004 O25): HV_ERROR.
//  - If the thread table fails after the task table succeeded, the task table stays registered and every task trap
//    returns HV_ERROR from then on (§4.2).
//  - Error codes (§4.3): HV_ERROR 0xfae94001, HV_BUSY 02, HV_BAD_ARGUMENT 03, HV_NO_RESOURCES 05, HV_NO_DEVICE 06,
//    HV_DENIED 07, HV_FAULT 08, HV_UNSUPPORTED 0f.

#pragma once

#include <stdint.h>

namespace RyzentoshCPUModel {

constexpr uint32_t kHvSuccess = 0;
constexpr uint32_t kHvError = 0xfae94001u;
constexpr uint32_t kHvBusy = 0xfae94002u;
constexpr uint32_t kHvBadArgument = 0xfae94003u;
constexpr uint32_t kHvNoResources = 0xfae94005u;
constexpr uint32_t kHvNoDevice = 0xfae94006u;
constexpr uint32_t kHvDenied = 0xfae94007u;
constexpr uint32_t kHvFault = 0xfae94008u;
constexpr uint32_t kHvUnsupported = 0xfae9400fu;

constexpr uint32_t kHvTrapCount = 14;   // per table, task and thread

enum class HvTrapKind : uint8_t { Task, Thread };

// A trap as the model sees it; the adapter's table holds xnu's hv_trap_t.
using HvTrapFn = uint32_t (*)(void *target, uint64_t arg);

// Ok: exactly kHvTrapCount entries, none NULL. A NULL `entries` is NullEntry at index 0.
enum class HvTrapTableCheck : uint8_t { Ok, WrongCount, NullEntry, Count };
// *badIndex (if not NULL) is the first NULL entry for NullEntry, else 0.
HvTrapTableCheck hvCheckTrapTable(const HvTrapFn *entries, uint32_t count, uint32_t *badIndex);

// What a trap does before its handler: proceed, or return `result` without touching anything.
struct HvTrapVerdict {
	bool proceed;
	uint32_t result;   // when !proceed
};

// backendDisabled: the thread table failed to register (§4.2), so every task trap returns HV_ERROR.
HvTrapVerdict hvCheckTrap(HvTrapKind kind, uint32_t index, const void *target, bool backendDisabled);

} // namespace RyzentoshCPUModel
