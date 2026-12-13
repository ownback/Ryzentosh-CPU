// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// A1's (RyzentoshCPUHV) shared result and log types for the start sequence and the kern.hv_support publish
// (docs/LLMs/decisions/ADR-0004-hvf-svm-backend.md §3.2, §3.2.2, §4.2). Pure, kernel-safe: no heap, no RTTI, no
// exceptions, no floating point, no static initializers.

#pragma once

#include <stdint.h>

namespace RyzentoshCPUModel {

// Why the §3.2 publish left kern.hv_support at 0 (HVSupportReason). Closed; the five names are §3.2.2's.
enum class HvPublishReason : uint8_t {
	None,
	Shape,         // hv_get_support's bytes are neither accepted whole-function shape, or can't be read (condition 2)
	Bounds,        // the address isn't 4-aligned inside the running kernel's __DATA,__common (condition 3)
	InitialValue,  // step 2: a witness didn't read 0 (or sysctlbyname failed or gave a wrong length)
	RootMounted,   // step 1: vfs_rootvnode() returned a vnode (condition 8)
	ReadBack,      // step 4: a witness didn't read 1 after the store; 0 was stored back
	Count
};
constexpr uint32_t kHvPublishReasonCount = static_cast<uint32_t>(HvPublishReason::Count);
// Stable strings: "none", "shape", "bounds", "initial-value", "root-mounted", "read-back".
const char *hvPublishReasonString(HvPublishReason reason);

// The steps of start(), in §4.2's order. None = no step failed.
enum class HvStartStep : uint8_t {
	None,
	Registries,       // locks and the VM/vCPU registries (§4.5)
	Callbacks,        // hv_set_callbacks
	Commpage,         // the clock commpage (§4.11)
	Sysctls,          // kern.hv.* (§4.11)
	Properties,       // the diagnostic properties
	TaskTraps,        // hv_set_traps(HV_TASK_TRAP)
	ThreadTraps,      // hv_set_traps(HV_THREAD_TRAP)
	Publish,          // schedule the kern.hv_support publish (§3.2; ruling 5: it runs from a thread call)
	RegisterService,  // registerService()
	Count
};
constexpr uint32_t kHvStartStepCount = static_cast<uint32_t>(HvStartStep::Count);
// Stable strings: "none", "registries", "callbacks", "commpage", "sysctls", "properties", "task-traps",
// "thread-traps", "publish", "register-service".
const char *hvStartStepString(HvStartStep step);

enum class HvLogKind : uint8_t { Info, Fault };

enum class HvLogEvent : uint8_t {
	HeaderSlide,      // info, once per publish attempt that reaches the bounds check: a = header, b = __TEXT vmaddr (O12)
	Published,        // info: a = the address, b = mach_absolute_time() of the store (T1)
	PublishRefused,   // fault: publishReason names the check; nothing is left written
	NotOrdered,       // fault: step 5 found the root mounted; the value stays 1, HVSupportOrdered = false
	StartFailed,      // fault: step names the failed step; start()'s own steps were undone, start() returns false
	ThreadTrapsFailed,// fault: the task table stays registered, every task trap returns HV_ERROR, nothing is
	                  // published; HVSupportReason "thread-traps" (§4.2, ruling 6)
	Count
};

// One os_log line. Faults are os_log_fault.
struct HvLogLine {
	HvLogKind kind;
	HvLogEvent event;
	HvPublishReason publishReason;  // PublishRefused only, else None
	HvStartStep step;               // StartFailed and ThreadTrapsFailed only, else None
	uint64_t a;
	uint64_t b;
};

} // namespace RyzentoshCPUModel
