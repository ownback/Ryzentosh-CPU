// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// The service: start() (ADR-0002 §5.2), the worker thread and the lifecycle (§7), and the on-demand CStates property
// (§5.7). The gate is in PmAdapter.cpp over src/model/PmGate.*.

#include "RyzentoshCPUPM.h"

#include <kern/thread.h>
#include <libkern/OSAtomic.h>

#include "PmAdapter.h"
#include "PmLog.h"

OSDefineMetaClassAndStructors(RyzentoshCPUPM, IOService)

namespace RcpuPm {

namespace {
os_log_t gPmLog;
} // namespace

os_log_t pmLog() {
	os_log_t log = __atomic_load_n(&gPmLog, __ATOMIC_ACQUIRE);
	return log != nullptr ? log : OS_LOG_DEFAULT;
}

void initPmLog() {
	if (__atomic_load_n(&gPmLog, __ATOMIC_ACQUIRE) != nullptr)
		return;
	os_log_t log = os_log_create("com.ryzentosh.cpu", "pm");
	os_log_t expected = nullptr;
	// If a second instance raced this one, its object is left unused: a theoretical case, since only the claimed
	// instance gets past start().
	(void)__atomic_compare_exchange_n(&gPmLog, &expected, log, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
}

} // namespace RcpuPm

bool RyzentoshCPUPM::start(IOService *provider) {
	if (!IOService::start(provider))
		return false;
	RcpuPm::initPmLog();
	// §5.2: the claim, CStatesPhase, then the worker (retain, kernel_thread_start, thread_deallocate). A thread that
	// can't start was published as a refusal; start() still succeeds so that the reason stays in ioreg.
	if (!RcpuPm::startPm(this, &RyzentoshCPUPM::workerMain)) {
		IOService::stop(provider);
		return false;
	}
	return true;
}

// §7: nothing is freed. The worker holds its own retain; after registration nothing depends on this object.
void RyzentoshCPUPM::stop(IOService *provider) { IOService::stop(provider); }

void RyzentoshCPUPM::workerMain(void *param, wait_result_t result) {
	(void)result;
	auto *self = static_cast<RyzentoshCPUPM *>(param);
	RcpuPm::runPmWorker(self);
	self->release();   // start()'s retain for the worker
	thread_terminate(current_thread());
}

// CStates (§5.7) is computed only when someone reads the properties: this adds it to a snapshot of the property
// table, so the registry itself never holds counters that go stale, and nothing runs on a timer. It reads the
// published blocks only (relaxed loads of per-CPU counters), never anything the worker still writes.
bool RyzentoshCPUPM::serializeProperties(OSSerialize *s) const {
	OSDictionary *snapshot = dictionaryWithProperties();
	if (snapshot == nullptr)
		return false;
	if (OSDictionary *cstates = RcpuPm::copyCStatesDictionary()) {
		snapshot->setObject("CStates", cstates);
		cstates->release();
	}
	const bool ok = snapshot->serialize(s);
	snapshot->release();
	return ok;
}
