// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// RyzentoshCPUHV's start() as a pure state machine over an abstract platform
// (docs/LLMs/decisions/ADR-0004-hvf-svm-backend.md §4.2, §3.2.2, condition 6; T16). Host-testable, kernel-safe: no
// heap, no RTTI, no exceptions, no floating point, no static initializers.
//
// The order (§4.2; AppleHV's, except that the trap tables come last):
//   registries -> hv_set_callbacks -> clock commpage -> kern.hv.* -> diagnostic properties
//   -> hv_set_traps(TASK) -> hv_set_traps(THREAD) -> schedule the kern.hv_support publish -> registerService()
// hvStart ends at "registered, publish scheduled" (Architect ruling 5 on PR CPU#14): the publish itself (§3.2) runs
// later, from a thread call the adapter enters in schedulePublish, as hvDeferredPublish. Only the publish-test and
// T16 builds schedule it; the production build's schedulePublish enters nothing, so kern.hv_support stays 0 (M1).
//
// Failure, fail closed, exactly one fault line in every case:
//  - A step before the task table fails: start()'s own earlier steps are undone in reverse, start() returns false
//    (AppleHV then takes the category as today) and the kext may still unload.
//  - The task table fails: the same, all five earlier steps undone.
//  - The thread table fails after the task table succeeded (ruling 6): nothing is undone (a released table could
//    still be executing on another CPU); every task trap returns HV_ERROR from then on; nothing is scheduled, so
//    kern.hv_support stays 0, and the reason is "thread-traps" (hvStartStepString); start() returns true so the
//    service keeps the category.
//  - The deferred publish refuses (§3.2.2; T16 shape, bounds, root mounted) or its read-back fails: kern.hv_support
//    is 0, HVSupportPublished = false with the reason (publishResult); both tables stay registered.
// Once hv_set_traps(TASK) has succeeded, nothing is ever released: terminate()/requestTerminate() return false and the
// kmod stop routine returns KERN_FAILURE (hvUnloadAllowed() is false; Architect ruling 4: a runtime gate). The adapter
// keeps the gate as an HvTrapsGate, Registering from just before hv_set_traps(TASK) is called (a trap may run before
// the call returns), and asks hvUnloadAllowed(HvTrapsGate) (reviewer F4 on M1).
//
// Once per boot (reviewer F7 on M1): every publishResource re-registers IOResources, so IOKit may probe and start this
// personality again while the category is empty. hvStartOnce runs hvStart at most once per boot: after a failure
// before the tables, later starts call no hook (no second fault line, no second set of callbacks, commpage or
// sysctls) and hvStartLatchAllowsProbe makes probe() decline, so AppleHV keeps the category.

#pragma once

#include <stdint.h>

#include "HvLog.h"
#include "HvSupportPublish.h"

namespace RyzentoshCPUModel {

struct HvStartPlatform {
	void *ctx;
	bool (*allocRegistries)(void *ctx);
	void (*freeRegistries)(void *ctx);
	bool (*setCallbacks)(void *ctx);
	void (*releaseCallbacks)(void *ctx);
	bool (*allocCommpage)(void *ctx);
	void (*freeCommpage)(void *ctx);
	bool (*registerSysctls)(void *ctx);
	void (*unregisterSysctls)(void *ctx);
	bool (*setProperties)(void *ctx);
	void (*removeProperties)(void *ctx);
	bool (*setTaskTraps)(void *ctx);
	bool (*setThreadTraps)(void *ctx);
	// The thread table failed: from now on every task trap returns HV_ERROR (hvCheckTrap's backendDisabled), and
	// HVSupportReason says "thread-traps".
	void (*disableTaskTraps)(void *ctx);
	// HVSupportPublished, HVSupportReason, HVSupportOrdered. Called once, by hvDeferredPublish after the publish ran.
	void (*publishResult)(void *ctx, const HvPublishResult *result);
	// Both tables are registered: enter the thread call that runs hvDeferredPublish (or, in the production build,
	// nothing). Can't fail: the thread call was allocated with the registries.
	void (*schedulePublish)(void *ctx);
	void (*registerService)(void *ctx);
	void (*log)(void *ctx, const HvLogLine *line);
};

struct HvStartResult {
	bool started;             // start()'s return value
	bool skipped;             // hvStartOnce: an earlier start this boot already ran; no hook was called
	HvStartStep failed;       // the step that failed, None if every step succeeded
	bool trapsRegistered;     // hv_set_traps(TASK) succeeded: never released
	bool taskTrapsDisabled;   // the thread table failed after the task table
	bool publishScheduled;    // schedulePublish ran (both tables registered)
};

HvStartResult hvStart(const HvStartPlatform &platform);

// The thread call's body (ruling 5): hvPublishSupport, then platform.publishResult exactly once with its result.
HvPublishResult hvDeferredPublish(const HvStartPlatform &platform, const HvPublishPlatform &publish,
                                  const HvSupportShapes &shapes);

// terminate(), requestTerminate() and the kmod stop routine: allowed only while no trap table is registered.
bool hvUnloadAllowed(const HvStartResult &result);

// The unload gate as the adapter holds it (F4). Open until hv_set_traps(TASK) is called; Registering during the call;
// Registered once it succeeded, back to Open if it failed.
enum class HvTrapsGate : uint8_t { Open, Registering, Registered };
bool hvUnloadAllowed(HvTrapsGate gate);
// The gate after hv_set_traps(TASK) returned.
HvTrapsGate hvTrapsGateAfter(bool registered);

// The once-per-boot start latch (F7), zero-initialized: Fresh. The adapter keeps one per boot (a global).
enum class HvStartLatch : uint8_t { Fresh, Running, Started, Failed };
// probe(): false once a start this boot failed (or is running, or succeeded: the category is taken either way).
bool hvStartLatchAllowsProbe(const uint8_t *latch);
// start(): claims the latch (Fresh -> Running) and runs hvStart, then records Started or Failed. If the latch wasn't
// Fresh, returns {started = false, skipped = true} without calling any hook.
HvStartResult hvStartOnce(uint8_t *latch, const HvStartPlatform &platform);

} // namespace RyzentoshCPUModel
