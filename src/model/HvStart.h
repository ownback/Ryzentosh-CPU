// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// RyzentoshCPUHV's start() as a pure state machine over an abstract platform
// (docs/LLMs/decisions/ADR-0004-hvf-svm-backend.md §4.2, §3.2.2, condition 6; T16). Host-testable, kernel-safe: no
// heap, no RTTI, no exceptions, no floating point, no static initializers.
//
// The order (§4.2; AppleHV's, except that the trap tables come last):
//   registries -> hv_set_callbacks -> clock commpage -> kern.hv.* -> diagnostic properties
//   -> hv_set_traps(TASK) -> hv_set_traps(THREAD) -> publish kern.hv_support (§3.2) -> registerService()
//
// Failure, fail closed, exactly one fault line in every case:
//  - A step before the task table fails: start()'s own earlier steps are undone in reverse, start() returns false
//    (AppleHV then takes the category as today) and the kext may still unload.
//  - The task table fails: the same, all five earlier steps undone.
//  - The thread table fails after the task table succeeded: nothing is undone (a released table could still be
//    executing on another CPU); every task trap returns HV_ERROR from then on; nothing is published, so
//    kern.hv_support stays 0; start() returns true so the service keeps the category.
//  - The publish refuses (§3.2.2; T16 shape, bounds, root mounted) or its read-back fails: kern.hv_support is 0,
//    HVSupportPublished = false with the reason; start() still returns true and both tables stay registered.
// Once hv_set_traps(TASK) has succeeded, nothing is ever released: terminate()/requestTerminate() return false and the
// kmod stop routine returns KERN_FAILURE (hvUnloadAllowed() is false).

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
	// The thread table failed: from now on every task trap returns HV_ERROR (hvCheckTrap's backendDisabled).
	void (*disableTaskTraps)(void *ctx);
	// HVSupportPublished, HVSupportReason, HVSupportOrdered. Called once, after the publish ran.
	void (*publishResult)(void *ctx, const HvPublishResult *result);
	void (*registerService)(void *ctx);
	void (*log)(void *ctx, const HvLogLine *line);
};

struct HvStartResult {
	bool started;             // start()'s return value
	HvStartStep failed;       // the step that failed (Publish for a refused publish), None if every step succeeded
	bool trapsRegistered;     // hv_set_traps(TASK) succeeded: never released
	bool taskTrapsDisabled;   // the thread table failed after the task table
	HvPublishResult publish;  // zero if the publish didn't run
};

HvStartResult hvStart(const HvStartPlatform &platform, const HvPublishPlatform &publish, const HvSupportShapes &shapes);

// terminate(), requestTerminate() and the kmod stop routine: allowed only while no trap table is registered.
bool hvUnloadAllowed(const HvStartResult &result);

} // namespace RyzentoshCPUModel
