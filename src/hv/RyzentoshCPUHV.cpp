// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// The service: probe() (ADR-0004 §4.2 gates), start() (§4.2 order, through HvAdapter.cpp) and the lifecycle rule
// that nothing registered is ever released (§4.2; Architect ruling 4).

#include "RyzentoshCPUHV.h"

#include "HvAdapter.h"

OSDefineMetaClassAndStructors(RyzentoshCPUHV, IOService)

// A no-go returns NULL: IOKit then starts the next candidate in the category, AppleHV, as today (§3.1, T13).
// After a start() this boot (reviewer F7) probe declines at once: a failed start isn't retried and logs once.
IOService *RyzentoshCPUHV::probe(IOService *provider, SInt32 *score) {
	if (!RcpuHv::probeAllowed())
		return nullptr;
	if (RcpuHv::probeHv() != RyzentoshCPUModel::HvProbeReason::None)
		return nullptr;
	return IOService::probe(provider, score);
}

bool RyzentoshCPUHV::start(IOService *provider) {
	if (!IOService::start(provider))
		return false;
	if (!RcpuHv::startHv(this)) {
		// A step before the task table failed and was undone (or an earlier start() this boot already ran):
		// AppleHV can take the category.
		IOService::stop(provider);
		return false;
	}
	return true;
}

// Reached only when start() failed before the task table (terminate is refused after it).
void RyzentoshCPUHV::stop(IOService *provider) { IOService::stop(provider); }

bool RyzentoshCPUHV::terminate(IOOptionBits options) {
	if (RcpuHv::trapsRegistered())
		return false;
	return IOService::terminate(options);
}

bool RyzentoshCPUHV::requestTerminate(IOService *provider, IOOptionBits options) {
	if (RcpuHv::trapsRegistered())
		return false;
	return IOService::requestTerminate(provider, options);
}
