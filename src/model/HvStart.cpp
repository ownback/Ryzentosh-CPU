// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// RyzentoshCPUHV's start() as a state machine (ADR-0004 §4.2, §3.2.2; Architect rulings 1, 4, 5 and 6 on PR CPU#14).
// The order and the failure rules are in HvStart.h.

#include "HvStart.h"

namespace RyzentoshCPUModel {

namespace {

void fault(const HvStartPlatform &p, HvLogEvent event, HvStartStep step) {
	const HvLogLine line = {HvLogKind::Fault, event, HvPublishReason::None, step, 0, 0};
	p.log(p.ctx, &line);
}

// The steps before the task table, each with its undo.
struct Step {
	HvStartStep id;
	bool (*HvStartPlatform::*run)(void *);
	void (*HvStartPlatform::*undo)(void *);
};

constexpr Step kSteps[] = {
	{HvStartStep::Registries, &HvStartPlatform::allocRegistries, &HvStartPlatform::freeRegistries},
	{HvStartStep::Callbacks, &HvStartPlatform::setCallbacks, &HvStartPlatform::releaseCallbacks},
	{HvStartStep::Commpage, &HvStartPlatform::allocCommpage, &HvStartPlatform::freeCommpage},
	{HvStartStep::Sysctls, &HvStartPlatform::registerSysctls, &HvStartPlatform::unregisterSysctls},
	{HvStartStep::Properties, &HvStartPlatform::setProperties, &HvStartPlatform::removeProperties},
};
constexpr uint32_t kStepCount = static_cast<uint32_t>(sizeof kSteps / sizeof kSteps[0]);

// Undo steps [0, done) in reverse.
void unwind(const HvStartPlatform &p, uint32_t done) {
	while (done > 0) {
		done--;
		(p.*(kSteps[done].undo))(p.ctx);
	}
}

} // namespace

const char *hvStartStepString(HvStartStep step) {
	switch (step) {
	case HvStartStep::None: return "none";
	case HvStartStep::Registries: return "registries";
	case HvStartStep::Callbacks: return "callbacks";
	case HvStartStep::Commpage: return "commpage";
	case HvStartStep::Sysctls: return "sysctls";
	case HvStartStep::Properties: return "properties";
	case HvStartStep::TaskTraps: return "task-traps";
	case HvStartStep::ThreadTraps: return "thread-traps";
	case HvStartStep::Publish: return "publish";
	case HvStartStep::RegisterService: return "register-service";
	case HvStartStep::Count: break;
	}
	return "unknown";
}

HvStartResult hvStart(const HvStartPlatform &p) {
	HvStartResult r = {};
	r.failed = HvStartStep::None;

	for (uint32_t i = 0; i < kStepCount; i++) {
		if (!(p.*(kSteps[i].run))(p.ctx)) {
			unwind(p, i);
			r.failed = kSteps[i].id;
			fault(p, HvLogEvent::StartFailed, r.failed);
			return r;
		}
	}

	if (!p.setTaskTraps(p.ctx)) {
		unwind(p, kStepCount);
		r.failed = HvStartStep::TaskTraps;
		fault(p, HvLogEvent::StartFailed, r.failed);
		return r;
	}
	r.trapsRegistered = true;   // never released from here on (§4.2)
	r.started = true;

	if (!p.setThreadTraps(p.ctx)) {
		// Ruling 6: the task table stays, its traps answer HV_ERROR, nothing is published; the service keeps the
		// category.
		p.disableTaskTraps(p.ctx);
		r.taskTrapsDisabled = true;
		r.failed = HvStartStep::ThreadTraps;
		fault(p, HvLogEvent::ThreadTrapsFailed, r.failed);
		p.registerService(p.ctx);
		return r;
	}

	// Ruling 5: the publish runs later, from the thread call (hvDeferredPublish).
	p.schedulePublish(p.ctx);
	r.publishScheduled = true;
	p.registerService(p.ctx);
	return r;
}

HvPublishResult hvDeferredPublish(const HvStartPlatform &platform, const HvPublishPlatform &publish,
                                  const HvSupportShapes &shapes) {
	const HvPublishResult r = hvPublishSupport(publish, shapes);
	platform.publishResult(platform.ctx, &r);
	return r;
}

bool hvUnloadAllowed(const HvStartResult &result) { return !result.trapsRegistered; }

bool hvUnloadAllowed(HvTrapsGate gate) { return gate == HvTrapsGate::Open; }

HvTrapsGate hvTrapsGateAfter(bool registered) { return registered ? HvTrapsGate::Registered : HvTrapsGate::Open; }

bool hvStartLatchAllowsProbe(const uint8_t *latch) {
	return __atomic_load_n(latch, __ATOMIC_ACQUIRE) == static_cast<uint8_t>(HvStartLatch::Fresh);
}

HvStartResult hvStartOnce(uint8_t *latch, const HvStartPlatform &platform) {
	uint8_t expected = static_cast<uint8_t>(HvStartLatch::Fresh);
	if (!__atomic_compare_exchange_n(latch, &expected, static_cast<uint8_t>(HvStartLatch::Running), false,
	                                 __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
		HvStartResult r = {};
		r.failed = HvStartStep::None;
		r.skipped = true;
		return r;
	}
	const HvStartResult r = hvStart(platform);
	__atomic_store_n(latch, static_cast<uint8_t>(r.started ? HvStartLatch::Started : HvStartLatch::Failed),
	                 __ATOMIC_RELEASE);
	return r;
}

} // namespace RyzentoshCPUModel
