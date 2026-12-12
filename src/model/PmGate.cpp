// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// Written from ADR-0002 §5.2, §5.3 and §12; the facts are listed in PmGate.h and the headers it includes.

#include "PmGate.h"

namespace RyzentoshCPUModel {

namespace {

const char *const kReasonStrings[] = {
	"none",
	"thread-start",
	"worker-memory",
	"platform-wait",
	"fadt-unreadable",
	"fadt-cst-cnt",
	"shape-pmKextRegister",
	"shape-pmCPUControl",
	"common-section",
	"dispatch-outside-common",
	"dispatch-set",
	"xcpm-mode-unreadable",
	"xcpm-mode-nonzero",
	"cpu-set-properties",
	"cpu-set-count",
	"cpu-set-out-of-range",
	"cpu-set-duplicate",
	"cpu-set-apic",
	"inactive-before-callbacks",
	"shape-setPop",
	"shape-GetLCPU",
	"shape-initComplete",
	"initComplete-dispatch",
	"initDone-outside-common",
	"lcpu-null",
	"lcpu-cpu-num",
	"no-deep-state",
	"block-buffer",
	"inactive-before-register",
	"dispatch-set-late",
};
static_assert(sizeof kReasonStrings / sizeof kReasonStrings[0] == kPmGateReasonCount, "one string per reason");

const char *const kPhaseStrings[] = {
	"waiting for platform", "collecting", "checking", "registered", "refused", "dry run complete",
};
static_assert(sizeof kPhaseStrings / sizeof kPhaseStrings[0] == kPmGatePhaseCount, "one string per phase");

const char *const kCheckStrings[] = {
	"platform",
	"fadt",
	"shape-pmKextRegister",
	"shape-pmCPUControl",
	"dispatch-address",
	"dispatch-null",
	"xcpm-mode",
	"cpu-set",
	"service-active",
	"shape-setPop",
	"shape-GetLCPU",
	"shape-initComplete",
	"initComplete-targets",
	"lcpu",
	"deep-state",
	"blocks",
	"service-active-late",
	"dispatch-null-late",
	"kernel-uuid",
};
static_assert(sizeof kCheckStrings / sizeof kCheckStrings[0] == kPmGateCheckCount, "one string per check");

void setCheck(PmGateWork &w, PmGateCheck check, PmCheckResult result) {
	w.report.checks[static_cast<uint32_t>(check)] = result;
}

void pass(PmGateWork &w, PmGateCheck check) { setCheck(w, check, PmCheckResult::Passed); }

__attribute__((noinline)) void logLine(const PmPlatform &p, PmGateLogKind kind, uint32_t index, uint64_t a, uint64_t b, uint64_t c) {
	PmGateLogLine line = {kind, PmGateReason::None, index, a, b, c};
	p.log(p.ctx, &line);
}

PmGateReason cpuSetReason(CpuSetFailure f) {
	switch (f) {
	case CpuSetFailure::MissingProperties: return PmGateReason::CpuSetProperties;
	case CpuSetFailure::OutOfRange: return PmGateReason::CpuSetOutOfRange;
	case CpuSetFailure::Duplicate: return PmGateReason::CpuSetDuplicate;
	case CpuSetFailure::ApicMismatch: return PmGateReason::CpuSetApic;
	case CpuSetFailure::Count:
	default: return PmGateReason::CpuSetCount;
	}
}

// The code at `address` when it matches `pin`, else NULL.
const uint8_t *matchedCode(const PmPlatform &p, const ShapePin *pin, uint64_t address) {
	if (pin == nullptr || address == 0)
		return nullptr;
	const uint8_t *code = p.codeBytes(p.ctx, address, pin->length);
	return code != nullptr && shapeMatches(code, *pin) ? code : nullptr;
}

// The pin's mask at `index`, when it is a RIP-relative disp32.
const ShapeMask *ripMask(const ShapePin *pin, uint32_t index) {
	if (pin == nullptr || pin->masks == nullptr || index >= pin->maskCount)
		return nullptr;
	const ShapeMask &m = pin->masks[index];
	return m.kind == ShapeMaskKind::RipDisp32 ? &m : nullptr;
}

template <class Fn>
uint64_t fnAddress(Fn fn) {
	return static_cast<uint64_t>(reinterpret_cast<uintptr_t>(fn));
}

uint32_t nubsHeld(const PmGateWork &w) { return w.nubCount < kMaxCpus ? w.nubCount : kMaxCpus; }

void resetReport(PmGateReport &r) {
	r.reason = PmGateReason::None;
	for (uint32_t c = 0; c < kPmGateCheckCount; c++)
		r.checks[c] = PmCheckResult::NotRun;
	r.cpus = r.nubs = r.devices = r.cpusWithDeepState = r.uniqueTables = r.cpusWithoutTable = 0;
	r.caps = CpuIdleCaps {false, false, false, false, 0};
	r.lineBytes = 0;
	r.pm1 = PmPm1Registers {false, false, false, 0, 0, 0};
	r.registered = false;
}

void zeroBytes(uint8_t *p, uint64_t n) {
	for (uint64_t i = 0; i < n; i++)
		p[i] = 0;
}

// §5.2 step 5, §5.7: the PM1 status registers and PM1a control (BM_RLD), each read once with a 16-bit read and
// logged. Read-only: B1 writes no PM1 register here (§5.5, "BM_RLD: not written"). A port of 0 isn't read.
void readPm1Registers(const PmPlatform &p, PmGateWork &w) {
	PmPm1Registers &r = w.report.pm1;
	const FadtInfo &f = w.fadt;
	if (f.pm1aStatusPort != 0) {
		r.statusA = p.readPort16(p.ctx, f.pm1aStatusPort);
		r.statusARead = true;
	}
	if (f.pm1bStatusPort != 0) {
		r.statusB = p.readPort16(p.ctx, f.pm1bStatusPort);
		r.statusBRead = true;
	}
	if (f.pm1aControlPort != 0) {
		r.control = p.readPort16(p.ctx, f.pm1aControlPort);
		r.controlRead = true;
	}
	const uint64_t read = 1u << 16;
	logLine(p, PmGateLogKind::Pm1, 0, r.statusARead ? (r.statusA | read) : 0, r.statusBRead ? (r.statusB | read) : 0,
	        r.controlRead ? (r.control | read) : 0);
}

// §5.2 steps 3-4 for nub i: the source, then the parse. A CPU without a usable _CST keeps an empty table: the
// kernel's own hlt.
void collectCst(const PmPlatform &p, PmGateWork &w, uint32_t i) {
	const CstChoice c = chooseCstSource(w.nubs[i], w.devices, w.deviceCount);
	w.choices[i] = c;
	CStateTable &t = w.tables[i];
	t.count = 0;
	CstReport &r = w.cstReports[i];
	r = CstReport {};
	uint64_t flags = 0;
	if (c.source != CstSource::Halt) {
		const AcpiObject *obj = p.evaluateCst(p.ctx, c.source, c.source == CstSource::Provider ? i : c.device);
		flags |= 1u << 16;
		if (obj != nullptr)
			parseCst(*obj, t, r);
		else
			flags |= 1u << 17;
	}
	logLine(p, PmGateLogKind::Cst, i, static_cast<uint64_t>(c.source),
	        static_cast<uint64_t>(c.reason) | static_cast<uint64_t>(c.device) << 8,
	        t.count | static_cast<uint64_t>(r.status) << 8 | flags);
}

} // namespace

const char *pmGateReasonString(PmGateReason reason) {
	const uint32_t i = static_cast<uint32_t>(reason);
	return i < kPmGateReasonCount ? kReasonStrings[i] : "unknown";
}

const char *pmGateCheckString(PmGateCheck check) {
	const uint32_t i = static_cast<uint32_t>(check);
	return i < kPmGateCheckCount ? kCheckStrings[i] : "unknown";
}

const char *pmCheckResultString(PmCheckResult result) {
	switch (result) {
	case PmCheckResult::NotRun: return "not run";
	case PmCheckResult::Passed: return "passed";
	case PmCheckResult::Failed: return "failed";
	default: return "unknown";
	}
}

const char *pmGatePhaseString(PmGatePhase phase) {
	const uint32_t i = static_cast<uint32_t>(phase);
	return i < kPmGatePhaseCount ? kPhaseStrings[i] : "unknown";
}

bool kernelUuidMatchesPin(const char *uuid, uint32_t length) {
	const uint32_t pinned = sizeof kPinnedKernelUuid - 1;
	if (uuid == nullptr || length != pinned)
		return false;
	for (uint32_t i = 0; i < pinned; i++)
		if (uuid[i] != kPinnedKernelUuid[i])
			return false;
	return true;
}

uint32_t dropStatesOfType(CStateTable &table, uint8_t acpiType) {
	if (table.count > kMaxCStates)
		table.count = kMaxCStates;
	uint32_t kept = 0;
	for (uint32_t i = 0; i < table.count; i++)
		if (table.states[i].acpiType != acpiType)
			table.states[kept++] = table.states[i];
	const uint32_t dropped = table.count - kept;
	table.count = kept;
	return dropped;
}

bool sameCStateTable(const CStateTable &a, const CStateTable &b) {
	if (a.count != b.count || a.count > kMaxCStates)
		return false;
	for (uint32_t i = 0; i < a.count; i++) {
		const CState &x = a.states[i];
		const CState &y = b.states[i];
		if (x.acpiType != y.acpiType || x.method != y.method || x.address != y.address ||
		    x.latencyUs != y.latencyUs || x.powerMw != y.powerMw)
			return false;
	}
	return true;
}

PmStart startPmGate(const PmPlatform &p, uint32_t &claim) {
	if (!claimPmInstance(claim)) {
		logLine(p, PmGateLogKind::Declined, 0, 0, 0, 0);
		return PmStart::Declined;
	}
	p.publishPhase(p.ctx, PmGatePhase::WaitingForPlatform);
	if (!p.startThread(p.ctx)) {
		PmGateLogLine line = {PmGateLogKind::Fault, PmGateReason::ThreadStart, kPmNoCheck, 0, 0, 0};
		p.log(p.ctx, &line);
		p.publishPhase(p.ctx, PmGatePhase::Refused);
		p.publishRefusal(p.ctx, PmGateReason::ThreadStart);
		return PmStart::Refused;
	}
	return PmStart::Started;
}

PmGateReason refusePmGate(const PmPlatform &p, PmGateWork &w, PmGateCheck check, PmGateReason reason) {
	w.report.reason = reason;
	setCheck(w, check, PmCheckResult::Failed);
	PmGateLogLine line = {PmGateLogKind::Fault, reason, static_cast<uint32_t>(check), 0, 0, 0};
	p.log(p.ctx, &line);
	p.publishPhase(p.ctx, PmGatePhase::Refused);
	p.publishRefusal(p.ctx, reason);
	return reason;
}

PmGateReason buildPmBlocks(PmGateWork &w, uint32_t lineBytes, uint16_t bmPortA, uint16_t bmPortB, PmArena &arena) {
	arena.blocks = PmBlocks {nullptr, nullptr, 0, nullptr, 0, 0, 0, 0};
	const uint32_t cpus = w.realNcpus;
	if (cpus == 0 || cpus > kMaxCpus || lineBytes < kPmMinLineBytes || (lineBytes & (lineBytes - 1)) != 0)
		return PmGateReason::BlockBuffer;

	// Identical tables once.
	uint32_t unique = 0, without = 0;
	for (uint32_t n = 0; n < cpus; n++) {
		const uint32_t nub = w.nubOfCpu[n];
		if (nub >= kMaxCpus || w.tables[nub].count == 0) {
			w.tableOfCpu[n] = kNoIndex;
			without++;
			continue;
		}
		uint32_t k = 0;
		while (k < unique && !sameCStateTable(w.tables[w.uniqueNub[k]], w.tables[nub]))
			k++;
		if (k == unique)
			w.uniqueNub[unique++] = nub;
		w.tableOfCpu[n] = k;
	}
	w.report.uniqueTables = unique;
	w.report.cpusWithoutTable = without;

	// The layout, in the caller's buffer.
	const uint64_t need = pmArenaBytes(lineBytes, cpus, unique);
	if (arena.bytes == nullptr)
		return PmGateReason::BlockBuffer;
	const uint64_t misalign = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(arena.bytes)) & (lineBytes - 1);
	const uint64_t pad = misalign == 0 ? 0 : lineBytes - misalign;
	if (arena.size < pad || arena.size - pad < need)
		return PmGateReason::BlockBuffer;
	uint8_t *base = arena.bytes + pad;

	// The limits: a line of their own, "none" until a setter stores a limit.
	zeroBytes(base, lineBytes);
	PmLatencyLimits *limits = reinterpret_cast<PmLatencyLimits *>(base);
	latencyInit(*limits);

	// The shared tables, read-only from here on.
	const uint64_t tablesBytes = pmRoundUp(static_cast<uint64_t>(unique) * sizeof(PmIdleTable), lineBytes);
	zeroBytes(base + lineBytes, tablesBytes);
	PmIdleTable *tables = reinterpret_cast<PmIdleTable *>(base + lineBytes);
	for (uint32_t k = 0; k < unique; k++) {
		const CStateTable &src = w.tables[w.uniqueNub[k]];
		PmIdleTable &t = tables[k];
		t.count = src.count < kMaxCStates ? src.count : kMaxCStates;
		t.bmStatusPortA = bmPortA;
		t.bmStatusPortB = bmPortB;
		for (uint32_t i = 0; i < src.count && i < kMaxCStates; i++) {
			t.states[i].acpiType = src.states[i].acpiType;
			t.states[i].method = src.states[i].method;
			t.states[i].address = src.states[i].address;
			t.states[i].latencyUs = src.states[i].latencyUs;
			t.states[i].powerMw = src.states[i].powerMw;
		}
		buildIdleStates(src, t.idle);
	}

	// The blocks: the MONITOR line is reserved and never written; the header and counter lines are.
	uint8_t *first = base + lineBytes + tablesBytes;
	const uint64_t stride = pmBlockStride(lineBytes);
	for (uint32_t n = 0; n < cpus; n++) {
		uint8_t *block = first + static_cast<uint64_t>(n) * stride;
		zeroBytes(block + lineBytes, stride - lineBytes);
		PmCpuHeader *h = reinterpret_cast<PmCpuHeader *>(block + lineBytes);
		h->table = w.tableOfCpu[n] == kNoIndex ? nullptr : &tables[w.tableOfCpu[n]];
		h->lcpu = w.lcpu[n];
	}
	arena.blocks = PmBlocks {limits, tables, unique, first, stride, lineBytes, cpus, need};
	return PmGateReason::None;
}

namespace {

// The steps, split so that no frame grows large (-Wframe-larger-than); each refuses on its own failure.

// §5.2 steps 1-5.
__attribute__((noinline)) PmGateReason gateCollect(const PmPlatform &p, PmGateWork &w) {
	PmGateReport &rep = w.report;
	// Step 1: the platform nub, then the nubs B1 reads.
	if (!p.waitForPlatform(p.ctx))
		return refusePmGate(p, w, PmGateCheck::Platform, PmGateReason::PlatformWait);
	p.waitQuietNubs(p.ctx);
	pass(w, PmGateCheck::Platform);
	p.publishPhase(p.ctx, PmGatePhase::Collecting);

	// Step 2: the CPUs, keyed later by processor-number.
	w.nubCount = p.collectCpuNubs(p.ctx, w.nubs, kMaxCpus);
	rep.nubs = w.nubCount;
	const uint32_t nubs = nubsHeld(w);
	for (uint32_t i = 0; i < nubs; i++)
		logLine(p, PmGateLogKind::CpuNub, i, w.nubs[i].number, w.nubs[i].processorId, w.nubs[i].lapic);

	// Steps 3-4: each CPU's _CST.
	w.deviceCount = p.collectAcpiDevices(p.ctx, w.devices, kMaxAcpiProcDevices);
	rep.devices = w.deviceCount;
	for (uint32_t i = 0; i < nubs; i++)
		collectCst(p, w, i);

	// No AppleACPICPU at all: §5.3 step 3 would refuse it, and step 5's FADT read (on CPU 0's provider) can't run.
	// Refused here, with the reason step 3 gives, before the FADT (the ACPI0007 count is still reported).
	if (w.nubCount == 0)
		return refusePmGate(p, w, PmGateCheck::CpuSet, PmGateReason::CpuSetCount);

	// Step 5: the FADT, once.
	const uint8_t *fadt = nullptr;
	uint32_t fadtLength = 0;
	if (!p.readFadtTable(p.ctx, &fadt, &fadtLength)) {
		fadt = nullptr;
		fadtLength = 0;
	}
	w.fadt = readFadt(fadt, fadtLength);
	logLine(p, PmGateLogKind::Fadt, 0,
	        w.fadt.pm1aStatusPort | static_cast<uint64_t>(w.fadt.pm1bStatusPort) << 16,
	        w.fadt.cstCnt | static_cast<uint64_t>(w.fadt.type3Drop) << 8, w.fadt.pm1aControlPort);
	if (w.fadt.refusal == FadtRefusal::Unreadable)
		return refusePmGate(p, w, PmGateCheck::Fadt, PmGateReason::FadtUnreadable);
	readPm1Registers(p, w);   // before the CST_CNT refusal, so that C0 logs BM_RLD either way
	if (w.fadt.refusal == FadtRefusal::CstCnt)
		return refusePmGate(p, w, PmGateCheck::Fadt, PmGateReason::FadtCstCnt);
	pass(w, PmGateCheck::Fadt);
	return PmGateReason::None;
}

// §5.3 steps 1-2.
__attribute__((noinline)) PmGateReason gateKernel(const PmPlatform &p, const PmGatePins &pins, PmGateWork &w) {
	// Step 1: the build check, part 1, before any call into the PM interface.
	p.publishPhase(p.ctx, PmGatePhase::Checking);
	if (matchedCode(p, pins.pmKextRegister, p.pmKextRegisterAddress(p.ctx)) == nullptr)
		return refusePmGate(p, w, PmGateCheck::ShapePmKextRegister, PmGateReason::ShapePmKextRegister);
	pass(w, PmGateCheck::ShapePmKextRegister);
	const uint64_t control = p.pmCPUControlAddress(p.ctx);
	const uint8_t *controlCode = matchedCode(p, pins.pmCPUControl, control);
	const ShapeMask *dispatchMask = ripMask(pins.pmCPUControl, pins.controlDispatchMask);
	if (controlCode == nullptr || dispatchMask == nullptr)
		return refusePmGate(p, w, PmGateCheck::ShapePmCPUControl, PmGateReason::ShapePmCPUControl);
	pass(w, PmGateCheck::ShapePmCPUControl);
	w.dispatchAddr = ripTarget(control, controlCode, *dispatchMask);
	uint64_t headerAddr = 0, textVmaddr = 0, sectAddr = 0, sectSize = 0;
	if (!p.commonSection(p.ctx, &headerAddr, &textVmaddr, &sectAddr, &sectSize) ||
	    !slideSection(headerAddr, textVmaddr, sectAddr, sectSize, w.common))
		return refusePmGate(p, w, PmGateCheck::DispatchAddress, PmGateReason::CommonSection);
	if (!rangeHolds(w.common, w.dispatchAddr, sizeof(uint64_t), sizeof(uint64_t)))
		return refusePmGate(p, w, PmGateCheck::DispatchAddress, PmGateReason::DispatchOutsideCommon);
	pass(w, PmGateCheck::DispatchAddress);

	// Step 2: nobody has registered, and XCPM is off.
	if (p.readKernelPointer(p.ctx, w.dispatchAddr) != 0)
		return refusePmGate(p, w, PmGateCheck::DispatchNull, PmGateReason::DispatchSet);
	pass(w, PmGateCheck::DispatchNull);
	int64_t mode = -1;
	if (!p.xcpmMode(p.ctx, &mode))
		return refusePmGate(p, w, PmGateCheck::XcpmMode, PmGateReason::XcpmModeUnreadable);
	if (mode != 0)
		return refusePmGate(p, w, PmGateCheck::XcpmMode, PmGateReason::XcpmModeNonZero);
	pass(w, PmGateCheck::XcpmMode);
	return PmGateReason::None;
}

// §5.3 steps 3-6.
__attribute__((noinline)) PmGateReason gateCpus(const PmPlatform &p, const PmGatePins &pins, PmGateWork &w) {
	PmGateReport &rep = w.report;
	// Step 3: the CPU set, before any callback exists.
	w.realNcpus = p.realNcpus(p.ctx);
	rep.cpus = w.realNcpus;
	for (uint32_t n = 0; n < kMaxCpus; n++)
		w.apicIdOf[n] = 0;
	if (w.realNcpus >= 1 && w.realNcpus <= kMaxCpus)
		for (uint32_t n = 0; n < w.realNcpus; n++)
			w.apicIdOf[n] = p.apicId(p.ctx, n);
	w.cpuSet = checkCpuSet(w.nubs, w.nubCount, w.realNcpus, w.apicIdOf, w.nubOfCpu);
	if (w.cpuSet.failure != CpuSetFailure::None)
		return refusePmGate(p, w, PmGateCheck::CpuSet, cpuSetReason(w.cpuSet.failure));
	pass(w, PmGateCheck::CpuSet);
	const uint32_t cpus = w.realNcpus;   // == the nubs held, 1..kMaxCpus

	// Step 4: the callbacks only.
	if (p.isInactive(p.ctx))
		return refusePmGate(p, w, PmGateCheck::ServiceActive, PmGateReason::InactiveBeforeCallbacks);
	pass(w, PmGateCheck::ServiceActive);
	w.callbacks = PmCallbacks {};
	p.registerCallbacksOnly(p.ctx, kPmDispatchVersion, &w.callbacks);

	// Step 5: the build check, part 2, and initComplete's two targets (§12 item 2).
	if (matchedCode(p, pins.setPop, fnAddress(w.callbacks.setRtcPop)) == nullptr)
		return refusePmGate(p, w, PmGateCheck::ShapeSetPop, PmGateReason::ShapeSetPop);
	pass(w, PmGateCheck::ShapeSetPop);
	if (matchedCode(p, pins.getLcpu, fnAddress(w.callbacks.getLcpu)) == nullptr)
		return refusePmGate(p, w, PmGateCheck::ShapeGetLcpu, PmGateReason::ShapeGetLcpu);
	pass(w, PmGateCheck::ShapeGetLcpu);
	const uint64_t init = fnAddress(w.callbacks.initComplete);
	const uint8_t *initCode = matchedCode(p, pins.initComplete, init);
	const ShapeMask *initDispatch = ripMask(pins.initComplete, pins.initCompleteDispatchMask);
	const ShapeMask *initDone = ripMask(pins.initComplete, pins.initCompleteInitDoneMask);
	if (initCode == nullptr || initDispatch == nullptr || initDone == nullptr)
		return refusePmGate(p, w, PmGateCheck::ShapeInitComplete, PmGateReason::ShapeInitComplete);
	pass(w, PmGateCheck::ShapeInitComplete);
	if (ripTarget(init, initCode, *initDispatch) != w.dispatchAddr)
		return refusePmGate(p, w, PmGateCheck::InitCompleteTargets, PmGateReason::InitCompleteDispatch);
	w.initDoneAddr = ripTarget(init, initCode, *initDone);
	if (!rangeHolds(w.common, w.initDoneAddr, sizeof(uint32_t), sizeof(uint32_t)))
		return refusePmGate(p, w, PmGateCheck::InitCompleteTargets, PmGateReason::InitDoneOutsideCommon);
	pass(w, PmGateCheck::InitCompleteTargets);

	// Step 6: GetLCPU(n) is CPU n's.
	for (uint32_t n = 0; n < cpus; n++) {
		const uintptr_t lcpu = p.getLcpu(p.ctx, &w.callbacks, n);
		if (lcpu == 0)
			return refusePmGate(p, w, PmGateCheck::Lcpu, PmGateReason::LcpuNull);
		if (p.lcpuCpuNum(p.ctx, lcpu) != n)
			return refusePmGate(p, w, PmGateCheck::Lcpu, PmGateReason::LcpuCpuNum);
		w.lcpu[n] = lcpu;
	}
	pass(w, PmGateCheck::Lcpu);
	return PmGateReason::None;
}

// §5.3 steps 7-10.
__attribute__((noinline)) PmGateReason gateTables(const PmPlatform &p, PmGateWork &w, PmArena &arena) {
	PmGateReport &rep = w.report;
	const uint32_t cpus = w.realNcpus;
	// Steps 7-8: ARAT, then MWAIT; the drops, the FADT's type-3 drop first.
	const PmCpuidRegs leaf6 = p.cpuid(p.ctx, 6);
	const PmCpuidRegs leaf1 = p.cpuid(p.ctx, 1);
	const PmCpuidRegs leaf5 = p.cpuid(p.ctx, 5);
	CpuIdleCaps &caps = rep.caps;
	caps.arat = (leaf6.eax & (1u << 2)) != 0;
	caps.monitor = (leaf1.ecx & (1u << 3)) != 0;
	caps.mwaitEmx = (leaf5.ecx & (1u << 0)) != 0;
	caps.mwaitIbe = (leaf5.ecx & (1u << 1)) != 0;
	caps.leaf5Edx = leaf5.edx;
	const uint32_t line = monitorLineBytes(leaf5.ebx);
	rep.lineBytes = line;
	logLine(p, PmGateLogKind::Caps, 0,
	        (caps.arat ? 1u : 0u) | (caps.monitor ? 2u : 0u) | (caps.mwaitEmx ? 4u : 0u) | (caps.mwaitIbe ? 8u : 0u),
	        caps.leaf5Edx, line);
	for (uint32_t i = 0; i < nubsHeld(w); i++) {
		if (!w.fadt.type3Allowed)
			dropStatesOfType(w.tables[i], 3);
		applyCpuIdleCaps(w.tables[i], caps, w.drops[i]);
		ensureHaltC1(w.tables[i], w.drops[i]);   // state 0 is a C1, not by MWAIT (§12 items 31, 36)
	}

	// Step 9: something deeper than C1 is left.
	for (uint32_t n = 0; n < cpus; n++)
		if (hasDeepState(w.tables[w.nubOfCpu[n]]))
			rep.cpusWithDeepState++;
	if (rep.cpusWithDeepState == 0)
		return refusePmGate(p, w, PmGateCheck::DeepState, PmGateReason::NoDeepState);
	pass(w, PmGateCheck::DeepState);

	// Step 10: the tables and the per-CPU blocks; BM_STS only where type 3 survives.
	const uint16_t bmA = w.fadt.type3Allowed ? w.fadt.pm1aStatusPort : 0;
	const uint16_t bmB = w.fadt.type3Allowed ? w.fadt.pm1bStatusPort : 0;
	const PmGateReason built = buildPmBlocks(w, line, bmA, bmB, arena);
	if (built != PmGateReason::None)
		return refusePmGate(p, w, PmGateCheck::Blocks, built);
	pass(w, PmGateCheck::Blocks);
	logLine(p, PmGateLogKind::Tables, 0, arena.blocks.tableCount, rep.cpusWithoutTable, arena.blocks.bytesUsed);
	return PmGateReason::None;
}

} // namespace

PmGateReason runPmGateThroughBlocks(const PmPlatform &p, const PmGatePins &pins, PmGateWork &w, PmArena &arena) {
	resetReport(w.report);
	w.nubCount = w.deviceCount = w.realNcpus = 0;
	w.dispatchAddr = w.initDoneAddr = 0;
	w.common = KernelRange {0, 0};
	PmGateReason r = gateCollect(p, w);
	if (r == PmGateReason::None)
		r = gateKernel(p, pins, w);
	if (r == PmGateReason::None)
		r = gateCpus(p, pins, w);
	if (r == PmGateReason::None)
		r = gateTables(p, w, arena);
	return r;
}

} // namespace RyzentoshCPUModel
