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

} // namespace RyzentoshCPUModel
