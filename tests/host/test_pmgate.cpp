// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// H5 (ADR-0002 §8): the start and registration gate (§5.2, §5.3) over a fake platform that models the bench:
//  - 24 CPUs; providers PR00-PR0B (nub index 0-11) are the even CPUs, PR0C-PR17 (12-23) the odd ones;
//    processor-number = processor-id; processor-lapic = number below 12, number + 4 from 12 on (§3.5);
//  - ACPI0007 devices C000-C017 (device index 0-23), Integer _UID = index, each with the BIOS 4005 _CST (§3.7):
//    C1 FFH class 2 hint 0, C2 port 0x414 (18 µs), C3 port 0x415 (350 µs);
//  - FADT revision 6, PM1a_EVT_BLK 0x800, CST_CNT 0; CPUID: ARAT, MONITOR, EMX, IBE, leaf 5 EDX 0x11, line 64.
// The five kernel functions are our own synthetic byte strings (no Apple code); their pins are computed here the way
// gen_pins.py computes the real ones: SHA-256 of the bytes with every mask zeroed.

#include <cstddef>
#include <cstring>

#include "check.h"
#include "../../src/model/PmGate.h"
#include "../../src/model/Sha256.h"

using namespace RyzentoshCPUModel;

namespace {

// ---- The bench data -----------------------------------------------------------------------------------------------

constexpr uint32_t kBenchCpus = 24;
constexpr uint64_t kCommonStart = 0xffffff8000c9e000ull, kCommonSize = 0x1bcda0;
constexpr uint64_t kDispatchAddr = 0xffffff8000e01ba8ull, kInitDoneAddr = 0xffffff8000e01bb0ull;
constexpr uint64_t kAddrRegister = 0xffffff80003efe50ull, kAddrControl = 0xffffff80003ef8d0ull;
constexpr uint64_t kAddrSetPop = 0xffffff80003eb900ull, kAddrGetLcpu = 0xffffff80003ef640ull;
constexpr uint64_t kAddrInitComplete = 0xffffff80003f0080ull;

uint32_t benchLapic(uint32_t n) { return n < 12 ? n : n + 4; }

// Synthetic functions: generic x86-64 idioms, nothing from the kernel.
//   pmKextRegister: push rbp; mov rbp,rsp; cmp edi,0x66; jne +2; pop rbp; ret; int3 x2
const uint8_t kCodeRegister[16] = {0x55, 0x48, 0x89, 0xe5, 0x81, 0xff, 0x66, 0x00,
                                   0x00, 0x00, 0x75, 0x02, 0x5d, 0xc3, 0xcc, 0xcc};
//   pmCPUControl: push rbp; mov rbp,rsp; mov rax,[rip+d32] (mask 7..10, next 11); test rax,rax; je +4; pop rbp;
//   jmp [rax+0x40]; mov eax,-1; pop rbp; ret
const uint8_t kCodeControlTemplate[27] = {0x55, 0x48, 0x89, 0xe5, 0x48, 0x8b, 0x05, 0, 0, 0, 0, 0x48, 0x85, 0xc0,
                                          0x74, 0x04, 0x5d, 0xff, 0x60, 0x40, 0xb8, 0xff, 0xff, 0xff, 0xff, 0x5d, 0xc3};
const ShapeMask kMasksControl[1] = {{7, 11, ShapeMaskKind::RipDisp32}};
//   setPop: push rbp; mov rbp,rsp; mov rax,gs:[0]; mov [rax+0x15f0],rdi; pop rbp; ret
const uint8_t kCodeSetPop[20] = {0x55, 0x48, 0x89, 0xe5, 0x65, 0x48, 0x8b, 0x04, 0x25, 0x00,
                                 0x00, 0x00, 0x00, 0x48, 0x89, 0xb8, 0xf0, 0x15, 0x5d, 0xc3};
//   GetLCPU: push rbp; mov rbp,rsp; movsxd rdi,edi; lea rax,[rdi+0x1590]; pop rbp; ret
const uint8_t kCodeGetLcpu[16] = {0x55, 0x48, 0x89, 0xe5, 0x48, 0x63, 0xff, 0x48,
                                  0x8d, 0x87, 0x90, 0x15, 0x00, 0x00, 0x5d, 0xc3};
//   initComplete: push rbp; mov rax,[rip+d32] (mask 3..6, next 7); test rax,rax; je +2; call [rax];
//   mov dword [rip+d32],1 (mask 16..19, next 24); pop rbp; ret
const uint8_t kCodeInitTemplate[26] = {0x55, 0x48, 0x8b, 0x05, 0, 0, 0, 0, 0x48, 0x85, 0xc0, 0x74, 0x02,
                                       0xff, 0x10, 0xc7, 0x05, 0, 0, 0, 0, 0x01, 0x00, 0x00, 0x00, 0x5d};
const ShapeMask kMasksInit[2] = {{4, 8, ShapeMaskKind::RipDisp32}, {17, 25, ShapeMaskKind::RipDisp32}};

constexpr uint8_t kFfh = 0x7F, kSysIo = 0x01;
constexpr uint32_t kRegLen = 17;

// A _CST package, built as the kext adapter would from the evaluated object.
struct Cst {
	uint8_t regs[4][kRegLen];
	AcpiObject fields[4][4];
	AcpiObject elems[5];
	AcpiObject top;
	uint32_t entries;
};

void cstAdd(Cst &c, uint8_t space, uint8_t width, uint8_t offset, uint64_t address, uint64_t type, uint64_t latUs) {
	uint32_t i = c.entries++;
	uint8_t *r = c.regs[i];
	r[0] = 0x82;
	r[1] = 0x0C;
	r[2] = 0x00;
	r[3] = space;
	r[4] = width;
	r[5] = offset;
	r[6] = 1;
	for (uint32_t b = 0; b < 8; b++)
		r[7 + b] = static_cast<uint8_t>(address >> (8 * b));
	r[15] = 0x79;
	r[16] = 0x00;
	c.fields[i][0] = acpiBuffer(r, kRegLen);
	c.fields[i][1] = acpiInteger(type);
	c.fields[i][2] = acpiInteger(latUs);
	c.fields[i][3] = acpiInteger(0);
	c.elems[i + 1] = acpiPackage(c.fields[i], 4);
	c.elems[0] = acpiInteger(c.entries);
	c.top = acpiPackage(c.elems, c.entries + 1);
}

enum CstKind : uint8_t { CstBench, CstAlt, CstC1C3, CstFfhDeep, CstNoC1, CstC1Dropped, CstNone, CstKinds };

void buildCst(Cst &c, CstKind kind) {
	std::memset(&c, 0, sizeof c);
	switch (kind) {
	case CstBench:
	case CstAlt:
		cstAdd(c, kFfh, 2, 2, 0, 1, 1);
		cstAdd(c, kSysIo, 8, 0, 0x414, 2, 18);
		cstAdd(c, kSysIo, 8, 0, 0x415, 3, kind == CstAlt ? 400 : 350);
		break;
	case CstC1C3:
		cstAdd(c, kFfh, 2, 2, 0, 1, 1);
		cstAdd(c, kSysIo, 8, 0, 0x415, 3, 350);
		break;
	case CstFfhDeep:   // hints for C2 and C3, which leaf 5 EDX 0x11 doesn't support
		cstAdd(c, kFfh, 2, 2, 0x00, 1, 1);
		cstAdd(c, kFfh, 2, 2, 0x10, 2, 18);
		cstAdd(c, kFfh, 2, 2, 0x20, 3, 350);
		break;
	case CstNoC1:        // C2 and C3 only (§12 item 31)
		cstAdd(c, kSysIo, 8, 0, 0x414, 2, 18);
		cstAdd(c, kSysIo, 8, 0, 0x415, 3, 350);
		break;
	case CstC1Dropped:   // a SystemIO C1 at port 0, which the parser drops (BadPort), then C2 and C3
		cstAdd(c, kSysIo, 8, 0, 0, 1, 1);
		cstAdd(c, kSysIo, 8, 0, 0x414, 2, 18);
		cstAdd(c, kSysIo, 8, 0, 0x415, 3, 350);
		break;
	default:
		break;
	}
}

// ---- The fake platform --------------------------------------------------------------------------------------------

enum Hook : uint8_t {
	HStartThread, HWaitPlatform, HWaitQuiet, HCollectCpus, HCollectDevices, HEvalCst, HReadFadt, HRegisterAddr,
	HControlAddr, HCode, HCommon, HReadPointer, HXcpm, HRealNcpus, HApicId, HInactive, HRegisterCallbacks,
	HRegisterDispatch, HGetLcpu, HCpuNum, HCpuid, HInitComplete, HKernelUuid, HReadPort, HPublishBlocks, HCount,
};

constexpr uint32_t kMaxCalls = 1024;

struct Fake {
	// Behaviour.
	bool threadStarts;
	bool platformFound;
	CpuNub nubs[kMaxCpus];
	uint32_t nubCount;
	AcpiProcDevice devices[kBenchCpus];
	uint32_t deviceCount;
	CstKind cstOfDevice[kBenchCpus];
	bool fadtReadable;
	uint8_t fadt[276];
	uint8_t codeRegister[sizeof kCodeRegister];
	uint8_t codeControl[sizeof kCodeControlTemplate];
	uint8_t codeSetPop[sizeof kCodeSetPop];
	uint8_t codeGetLcpu[sizeof kCodeGetLcpu];
	uint8_t codeInit[sizeof kCodeInitTemplate];
	bool commonFound;
	uint64_t commonStart, commonSize;
	uint64_t dispatchValue[2];   // what pmDispatch reads at step 2 and at step 11
	bool xcpmReadable;
	int64_t xcpm;
	uint32_t ncpus;
	uint32_t apicOverride;       // CPU whose ml_get_apicid is wrong, or kNoIndex
	uint32_t inactiveAtCall;     // the isInactive call (1-based) that returns true; 0 = never
	uint64_t callbackSetPop;     // what the callbacks-only call writes into the setRTCPop slot
	uint32_t lcpuNullCpu, lcpuWrongCpu;
	bool arat, monitor;
	uint32_t leaf5Ebx, leaf5Ecx, leaf5Edx;
	const char *uuid;
	// Pins over the synthetic functions, computed in reset().
	ShapePin pinRegister, pinControl, pinSetPop, pinGetLcpu, pinInit;
	PmGatePins pins;
	// The x86_lcpu of each CPU.
	alignas(8) uint8_t lcpu[kBenchCpus][kLcpuSize];
	// Records.
	uint8_t calls[kMaxCalls];
	uint32_t callCount;
	uint32_t hookCount[HCount];
	uint32_t cpuidLeaves[8];
	uint32_t cpuidCount;
	PmGatePhase phases[8];
	uint32_t phaseCount;
	uint32_t registeredCount;
	uint32_t refusalCount;
	PmGateReason refusal;
	uint32_t logCount[16];
	PmGateReason faultReason;
	uint32_t faultIndex;
	uint32_t callbacksVersion, dispatchVersion;
	const PmDispatchTable *dispatchTable;
	bool callbacksPointerSet, dispatchCallbacksPointerSet;
	uint64_t limitAtRegister, busAtRegister;
	bool initBeforeRegister;
	bool publishedBeforeRegister;
	PmBlocks published;          // what publishBlocks was given
	uint64_t pointerReads[4];
	uint32_t pointerReadCount;
	uint16_t portValue[3];       // what the PM1a status, PM1b status and PM1a control ports read
	uint16_t portReads[8];
	uint32_t portReadCount;
	PmGateLogLine pm1Line;
};

Fake fake;
Cst csts[CstKinds];
PmGateWork work;
alignas(64) uint8_t arenaBuf[65536];
PmArena arena;

uint64_t addrOf(const void *fn) { return static_cast<uint64_t>(reinterpret_cast<uintptr_t>(fn)); }

void putDisp(uint8_t *code, const ShapeMask &m, uint64_t fnAddr, uint64_t target) {
	const uint64_t d = target - (fnAddr + m.nextIp);
	for (uint32_t i = 0; i < 4; i++)
		code[m.offset + i] = static_cast<uint8_t>(d >> (8 * i));
}

void makePin(ShapePin &pin, const char *name, const uint8_t *code, uint32_t length, const ShapeMask *masks,
             uint32_t maskCount) {
	static uint8_t copy[64];
	std::memcpy(copy, code, length);
	for (uint32_t m = 0; m < maskCount; m++)
		std::memset(copy + masks[m].offset, 0, 4);
	pin.name = name;
	pin.length = length;
	pin.masks = masks;
	pin.maskCount = maskCount;
	sha256(copy, length, pin.sha256);
}

void put32(uint8_t *t, uint32_t off, uint32_t v) {
	for (uint32_t i = 0; i < 4; i++)
		t[off + i] = static_cast<uint8_t>(v >> (8 * i));
}

void buildFadt() {
	uint8_t *t = fake.fadt;
	std::memset(t, 0, sizeof fake.fadt);
	std::memcpy(t, "FACP", 4);
	put32(t, 4, 276);
	t[8] = 6;
	put32(t, 56, 0x800);   // PM1a_EVT_BLK
	put32(t, 64, 0x804);   // PM1a_CNT_BLK
	t[88] = 4;             // PM1_EVT_LEN
	put32(t, 112, 0x000084A5);
	t[148] = kSysIo;       // X_PM1a_EVT_BLK
	t[149] = 32;
	put32(t, 152, 0x800);
	t[172] = kSysIo;       // X_PM1a_CNT_BLK
	t[173] = 16;
	put32(t, 176, 0x804);
}

void reset() {
	std::memset(&fake, 0, sizeof fake);
	std::memset(&work, 0xa5, sizeof work);   // the gate must not rely on a zeroed workspace
	fake.threadStarts = true;
	fake.platformFound = true;
	for (uint32_t i = 0; i < kBenchCpus; i++) {
		uint32_t n = i < 12 ? 2 * i : 2 * (i - 12) + 1;
		fake.nubs[i] = {true, n, n, benchLapic(n), false};
		fake.devices[i] = {true, i, true};
		fake.cstOfDevice[i] = CstBench;
		uint32_t num = i;
		std::memcpy(fake.lcpu[i] + kLcpuCpuNum, &num, sizeof num);
	}
	fake.nubCount = kBenchCpus;
	fake.deviceCount = kBenchCpus;
	fake.fadtReadable = true;
	buildFadt();
	std::memcpy(fake.codeRegister, kCodeRegister, sizeof kCodeRegister);
	std::memcpy(fake.codeControl, kCodeControlTemplate, sizeof kCodeControlTemplate);
	std::memcpy(fake.codeSetPop, kCodeSetPop, sizeof kCodeSetPop);
	std::memcpy(fake.codeGetLcpu, kCodeGetLcpu, sizeof kCodeGetLcpu);
	std::memcpy(fake.codeInit, kCodeInitTemplate, sizeof kCodeInitTemplate);
	putDisp(fake.codeControl, kMasksControl[0], kAddrControl, kDispatchAddr);
	putDisp(fake.codeInit, kMasksInit[0], kAddrInitComplete, kDispatchAddr);
	putDisp(fake.codeInit, kMasksInit[1], kAddrInitComplete, kInitDoneAddr);
	makePin(fake.pinRegister, "pmKextRegister", fake.codeRegister, sizeof kCodeRegister, nullptr, 0);
	makePin(fake.pinControl, "pmCPUControl", fake.codeControl, sizeof kCodeControlTemplate, kMasksControl, 1);
	makePin(fake.pinSetPop, "setPop", fake.codeSetPop, sizeof kCodeSetPop, nullptr, 0);
	makePin(fake.pinGetLcpu, "pmGetLogicalCPU", fake.codeGetLcpu, sizeof kCodeGetLcpu, nullptr, 0);
	makePin(fake.pinInit, "pmInitComplete", fake.codeInit, sizeof kCodeInitTemplate, kMasksInit, 2);
	fake.pins = {&fake.pinRegister, &fake.pinControl, &fake.pinSetPop, &fake.pinGetLcpu, &fake.pinInit, 0, 0, 1};
	fake.commonFound = true;
	fake.commonStart = kCommonStart;
	fake.commonSize = kCommonSize;
	fake.xcpmReadable = true;
	fake.ncpus = kBenchCpus;
	fake.apicOverride = kNoIndex;
	fake.callbackSetPop = kAddrSetPop;
	fake.lcpuNullCpu = kNoIndex;
	fake.lcpuWrongCpu = kNoIndex;
	fake.arat = true;
	fake.monitor = true;
	fake.leaf5Ebx = 64;
	fake.leaf5Ecx = 3;
	fake.leaf5Edx = 0x11;
	fake.uuid = "1291D44A-C0CD-3AC7-A9E4-CA2749B33959";
	for (uint32_t k = 0; k < CstKinds; k++)
		buildCst(csts[k], static_cast<CstKind>(k));
	arena = {arenaBuf, sizeof arenaBuf, {}};
}

void called(Hook h) {
	if (fake.callCount < kMaxCalls)
		fake.calls[fake.callCount++] = h;
	fake.hookCount[h]++;
}

bool fStartThread(void *) { called(HStartThread); return fake.threadStarts; }
bool fWaitPlatform(void *) { called(HWaitPlatform); return fake.platformFound; }
void fWaitQuiet(void *) { called(HWaitQuiet); }
uint32_t fCollectCpus(void *, CpuNub *out, uint32_t max) {
	called(HCollectCpus);
	for (uint32_t i = 0; i < fake.nubCount && i < max; i++)
		out[i] = fake.nubs[i];
	return fake.nubCount;
}
uint32_t fCollectDevices(void *, AcpiProcDevice *out, uint32_t max) {
	called(HCollectDevices);
	for (uint32_t i = 0; i < fake.deviceCount && i < max && i < kBenchCpus; i++)
		out[i] = fake.devices[i];
	return fake.deviceCount;
}
const AcpiObject *fEvalCst(void *, CstSource source, uint32_t index) {
	called(HEvalCst);
	if (source == CstSource::Provider)
		return &csts[CstBench].top;
	if (index >= kBenchCpus || fake.cstOfDevice[index] == CstNone)
		return nullptr;
	return &csts[fake.cstOfDevice[index]].top;
}
bool fReadFadt(void *, const uint8_t **table, uint32_t *length) {
	called(HReadFadt);
	if (!fake.fadtReadable)
		return false;
	*table = fake.fadt;
	*length = sizeof fake.fadt;
	return true;
}
uint16_t fReadPort(void *, uint16_t port) {
	called(HReadPort);
	if (fake.portReadCount < 8)
		fake.portReads[fake.portReadCount++] = port;
	switch (port) {
	case 0x800: return fake.portValue[0];
	case 0x900: return fake.portValue[1];
	case 0x804: return fake.portValue[2];
	default: return 0xFFFF;
	}
}
uint64_t fRegisterAddr(void *) { called(HRegisterAddr); return kAddrRegister; }
uint64_t fControlAddr(void *) { called(HControlAddr); return kAddrControl; }
const uint8_t *fCode(void *, uint64_t address, uint32_t length) {
	called(HCode);
	struct { uint64_t addr; const uint8_t *code; uint32_t size; } fns[5] = {
		{kAddrRegister, fake.codeRegister, sizeof fake.codeRegister},
		{kAddrControl, fake.codeControl, sizeof fake.codeControl},
		{kAddrSetPop, fake.codeSetPop, sizeof fake.codeSetPop},
		{kAddrGetLcpu, fake.codeGetLcpu, sizeof fake.codeGetLcpu},
		{kAddrInitComplete, fake.codeInit, sizeof fake.codeInit},
	};
	for (auto &f : fns)
		if (f.addr == address)
			return length <= f.size ? f.code : nullptr;
	return nullptr;
}
bool fCommon(void *, uint64_t *headerAddr, uint64_t *textVmaddr, uint64_t *sectAddr, uint64_t *sectSize) {
	called(HCommon);
	*headerAddr = 0xffffff8000200000ull;   // a slid header: shift 0
	*textVmaddr = 0xffffff8000200000ull;
	*sectAddr = fake.commonStart;
	*sectSize = fake.commonSize;
	return fake.commonFound;
}
uint64_t fReadPointer(void *, uint64_t address) {
	called(HReadPointer);
	uint32_t i = fake.pointerReadCount++;
	if (i < 4)
		fake.pointerReads[i] = address;
	return fake.dispatchValue[i < 2 ? i : 1];
}
bool fXcpm(void *, int64_t *mode) {
	called(HXcpm);
	*mode = fake.xcpm;
	return fake.xcpmReadable;
}
uint32_t fRealNcpus(void *) { called(HRealNcpus); return fake.ncpus; }
uint32_t fApicId(void *, uint32_t cpu) {
	called(HApicId);
	return cpu == fake.apicOverride ? 0xEE : benchLapic(cpu);
}
bool fInactive(void *) {
	called(HInactive);
	return fake.hookCount[HInactive] == fake.inactiveAtCall;
}
template <class Fn>
Fn fnAt(uint64_t address) {
	return reinterpret_cast<Fn>(static_cast<uintptr_t>(address));
}
void fRegisterCallbacks(void *, uint32_t version, PmCallbacks *cb) {
	called(HRegisterCallbacks);
	fake.callbacksVersion = version;
	fake.callbacksPointerSet = cb != nullptr;
	std::memset(cb, 0, sizeof *cb);
	cb->setRtcPop = fnAt<uint64_t (*)(uint64_t)>(fake.callbackSetPop);
	cb->initComplete = fnAt<void (*)()>(kAddrInitComplete);
	cb->getLcpu = fnAt<void *(*)(int)>(kAddrGetLcpu);
	cb->getMyLcpu = fnAt<void *(*)()>(kAddrGetLcpu + 0x30);
}
void fRegisterDispatch(void *, uint32_t version, const PmDispatchTable *table, PmCallbacks *cb) {
	called(HRegisterDispatch);
	fake.dispatchVersion = version;
	fake.dispatchTable = table;
	fake.dispatchCallbacksPointerSet = cb != nullptr;
	// The setters are reachable from here on: they must find the published blocks (S2).
	fake.publishedBeforeRegister = fake.hookCount[HPublishBlocks] == 1 && fake.published.limits == arena.blocks.limits;
	fake.limitAtRegister = latencyLimitNs(*fake.published.limits);
	fake.busAtRegister = latencyGetBus(*fake.published.limits);
	fake.initBeforeRegister = fake.hookCount[HInitComplete] != 0;
}
void fPublishBlocks(void *, const PmBlocks *blocks) {
	called(HPublishBlocks);
	fake.published = *blocks;
}
uintptr_t fGetLcpu(void *, const PmCallbacks *cb, uint32_t cpu) {
	called(HGetLcpu);
	if (addrOf(reinterpret_cast<const void *>(cb->getLcpu)) != kAddrGetLcpu || cpu >= kBenchCpus ||
	    cpu == fake.lcpuNullCpu)
		return 0;
	return reinterpret_cast<uintptr_t>(fake.lcpu[cpu]);
}
uint32_t fCpuNum(void *, uintptr_t lcpu) {
	called(HCpuNum);
	uint32_t n = lcpuCpuNum(lcpu);
	return n == fake.lcpuWrongCpu ? n + 1 : n;
}
PmCpuidRegs fCpuid(void *, uint32_t leaf) {
	called(HCpuid);
	if (fake.cpuidCount < 8)
		fake.cpuidLeaves[fake.cpuidCount++] = leaf;
	switch (leaf) {
	case 1: return {0x00A60F12, 0, fake.monitor ? 0x7EF8320Bu : 0x7EF83203u, 0x178BFBFF};
	case 5: return {64, fake.leaf5Ebx, fake.leaf5Ecx, fake.leaf5Edx};
	case 6: return {fake.arat ? 4u : 0u, 0, 1, 0};
	default: return {0, 0, 0, 0};
	}
}
void fInitComplete(void *, const PmCallbacks *) { called(HInitComplete); }
void fPhase(void *, PmGatePhase phase) {
	if (fake.phaseCount < 8)
		fake.phases[fake.phaseCount++] = phase;
}
void fRegistered(void *) { fake.registeredCount++; }
void fRefusal(void *, PmGateReason reason) {
	fake.refusalCount++;
	fake.refusal = reason;
}
void fLog(void *, const PmGateLogLine *line) {
	fake.logCount[static_cast<uint32_t>(line->kind)]++;
	if (line->kind == PmGateLogKind::Fault) {
		fake.faultReason = line->reason;
		fake.faultIndex = line->index;
	}
	if (line->kind == PmGateLogKind::Pm1)
		fake.pm1Line = *line;
}
bool fKernelUuid(void *, const char **uuid, uint32_t *length) {
	called(HKernelUuid);
	*uuid = fake.uuid;
	*length = static_cast<uint32_t>(std::strlen(fake.uuid));
	return true;
}

PmPlatform platform(bool dryRun = false) {
	return PmPlatform {
		nullptr, fStartThread, fWaitPlatform, fWaitQuiet, fCollectCpus, fCollectDevices, fEvalCst, fReadFadt, fReadPort,
		fRegisterAddr, fControlAddr, fCode, fCommon, fReadPointer, fXcpm, fRealNcpus, fApicId, fInactive,
		fRegisterCallbacks, fPublishBlocks, dryRun ? nullptr : fRegisterDispatch, fGetLcpu, fCpuNum, fCpuid, fInitComplete, fPhase,
		fRegistered, fRefusal, fLog, dryRun ? fKernelUuid : nullptr,
	};
}

uint64_t kIdle(uint64_t) { return 0; }
void kSet(uint64_t) {}
uint64_t kGet() { return 0; }
constexpr PmDispatchTable kTable = makeDispatchTable(kIdle, kSet, kGet, kSet, kGet);

PmGateReason runRegister() {
	PmPlatform p = platform();
	return runPmGate<PmGateMode::Register>(p, fake.pins, kTable, work, arena);
}
PmGateReason runDry() {
	PmPlatform p = platform(true);
	return runPmGate<PmGateMode::DryRun>(p, fake.pins, kTable, work, arena);
}

uint32_t faults() { return fake.logCount[static_cast<uint32_t>(PmGateLogKind::Fault)]; }
PmCheckResult checkOf(PmGateCheck c) { return work.report.checks[static_cast<uint32_t>(c)]; }

// No registration and exactly one reason, on every channel.
void expectRefusal(PmGateReason got, PmGateReason want) {
	CHECK(got == want);
	CHECK(work.report.reason == want);
	CHECK(!work.report.registered);
	CHECK_EQ(fake.hookCount[HRegisterDispatch], 0u);
	CHECK_EQ(fake.hookCount[HInitComplete], 0u);
	CHECK_EQ(fake.registeredCount, 0u);
	CHECK_EQ(faults(), 1u);
	CHECK(fake.faultReason == want);
	CHECK_EQ(fake.refusalCount, 1u);
	CHECK(fake.refusal == want);
	CHECK(fake.phaseCount >= 1 && fake.phases[fake.phaseCount - 1] == PmGatePhase::Refused);
	uint32_t failed = 0;
	for (uint32_t c = 0; c < kPmGateCheckCount; c++)   // kern.uuid is reported, never a refusal
		if (c != static_cast<uint32_t>(PmGateCheck::KernelUuid))
			failed += work.report.checks[c] == PmCheckResult::Failed ? 1 : 0;
	CHECK_EQ(failed, 1u);
}

PmGateReason refusedWith() { return runRegister(); }

} // namespace

// ---- Registration on the bench ------------------------------------------------------------------------------------

TEST(pmgate_bench_registers) {
	reset();
	CHECK(runRegister() == PmGateReason::None);
	CHECK(work.report.reason == PmGateReason::None);
	CHECK(work.report.registered);
	CHECK_EQ(fake.hookCount[HRegisterCallbacks], 1u);
	CHECK_EQ(fake.hookCount[HRegisterDispatch], 1u);
	CHECK_EQ(fake.hookCount[HInitComplete], 1u);
	CHECK_EQ(fake.callbacksVersion, 102u);
	CHECK_EQ(fake.dispatchVersion, 102u);
	CHECK(fake.callbacksPointerSet && fake.dispatchCallbacksPointerSet);
	CHECK(fake.dispatchTable == &kTable);
	CHECK(!fake.initBeforeRegister);
	// The blocks were published once, before registerDispatch made the setters reachable (S2).
	CHECK_EQ(fake.hookCount[HPublishBlocks], 1u);
	CHECK(fake.publishedBeforeRegister);
	CHECK(fake.published.firstBlock == arena.blocks.firstBlock && fake.published.cpuCount == 24u);
	CHECK_EQ(fake.registeredCount, 1u);
	CHECK_EQ(fake.refusalCount, 0u);
	CHECK_EQ(faults(), 0u);
	CHECK_EQ(fake.phaseCount, 3u);
	CHECK(fake.phases[0] == PmGatePhase::Collecting);
	CHECK(fake.phases[1] == PmGatePhase::Checking);
	CHECK(fake.phases[2] == PmGatePhase::Registered);
	for (uint32_t c = 0; c < kPmGateCheckCount; c++)
		CHECK(work.report.checks[c] == (c == static_cast<uint32_t>(PmGateCheck::KernelUuid) ? PmCheckResult::NotRun
		                                                                                    : PmCheckResult::Passed));
	CHECK_EQ(work.report.cpus, 24u);
	CHECK_EQ(work.report.nubs, 24u);
	CHECK_EQ(work.report.devices, 24u);
	CHECK_EQ(work.report.cpusWithDeepState, 24u);
	CHECK_EQ(work.report.uniqueTables, 1u);
	CHECK_EQ(work.report.cpusWithoutTable, 0u);
	CHECK_EQ(work.report.lineBytes, 64u);
	CHECK(work.report.caps.arat && work.report.caps.monitor && work.report.caps.mwaitEmx && work.report.caps.mwaitIbe);
	CHECK_EQ(work.report.caps.leaf5Edx, 0x11u);
	// The decoded addresses (pmCPUControl's and initComplete's targets) and the two pmDispatch reads.
	CHECK(work.dispatchAddr == kDispatchAddr);
	CHECK(work.initDoneAddr == kInitDoneAddr);
	CHECK_EQ(fake.pointerReadCount, 2u);
	CHECK(fake.pointerReads[0] == kDispatchAddr && fake.pointerReads[1] == kDispatchAddr);
	// The limits read "none" when the table becomes reachable.
	CHECK(fake.limitAtRegister == kLimitNone);
	CHECK(fake.busAtRegister == kDelayUnset);
	// Logs: one CPU line and one _CST line per nub, the FADT, the caps, the tables, the registration.
	CHECK_EQ(fake.logCount[static_cast<uint32_t>(PmGateLogKind::CpuNub)], 24u);
	CHECK_EQ(fake.logCount[static_cast<uint32_t>(PmGateLogKind::Cst)], 24u);
	CHECK_EQ(fake.logCount[static_cast<uint32_t>(PmGateLogKind::Fadt)], 1u);
	CHECK_EQ(fake.logCount[static_cast<uint32_t>(PmGateLogKind::Pm1)], 1u);
	CHECK_EQ(fake.logCount[static_cast<uint32_t>(PmGateLogKind::Caps)], 1u);
	CHECK_EQ(fake.logCount[static_cast<uint32_t>(PmGateLogKind::Tables)], 1u);
	CHECK_EQ(fake.logCount[static_cast<uint32_t>(PmGateLogKind::Registered)], 1u);
	CHECK_EQ(fake.logCount[static_cast<uint32_t>(PmGateLogKind::DryRun)], 0u);
	// The join: CPU 2 is PR01 (nub 1) and reads C002; CPU 12 is PR06 (nub 6) and reads C00C.
	CHECK_EQ(work.nubOfCpu[2], 1u);
	CHECK(work.choices[1].source == CstSource::Device && work.choices[1].device == 2);
	CHECK_EQ(work.nubOfCpu[12], 6u);
	CHECK(work.choices[6].device == 12);
}

TEST(pmgate_hook_order) {
	reset();
	CHECK(runRegister() == PmGateReason::None);
	static Hook want[kMaxCalls];
	uint32_t n = 0;
	want[n++] = HWaitPlatform;
	want[n++] = HWaitQuiet;
	want[n++] = HCollectCpus;
	want[n++] = HCollectDevices;
	for (uint32_t i = 0; i < kBenchCpus; i++)
		want[n++] = HEvalCst;
	want[n++] = HReadFadt;
	want[n++] = HReadPort;   // PM1a status
	want[n++] = HReadPort;   // PM1a control (no PM1b on the bench)
	want[n++] = HRegisterAddr;
	want[n++] = HCode;
	want[n++] = HControlAddr;
	want[n++] = HCode;
	want[n++] = HCommon;
	want[n++] = HReadPointer;
	want[n++] = HXcpm;
	want[n++] = HRealNcpus;
	for (uint32_t i = 0; i < kBenchCpus; i++)
		want[n++] = HApicId;
	want[n++] = HInactive;
	want[n++] = HRegisterCallbacks;
	want[n++] = HCode;   // setPop
	want[n++] = HCode;   // GetLCPU
	want[n++] = HCode;   // initComplete
	for (uint32_t i = 0; i < kBenchCpus; i++) {
		want[n++] = HGetLcpu;
		want[n++] = HCpuNum;
	}
	want[n++] = HCpuid;   // 6: ARAT
	want[n++] = HCpuid;   // 1: MONITOR
	want[n++] = HCpuid;   // 5: EMX, IBE, sub-states, line size
	want[n++] = HPublishBlocks;   // step 10 built them; before step 11, so a step-11 refusal still shows them
	want[n++] = HInactive;
	want[n++] = HReadPointer;
	want[n++] = HRegisterDispatch;
	want[n++] = HInitComplete;
	CHECK_EQ(fake.callCount, n);
	bool same = fake.callCount == n;
	for (uint32_t i = 0; same && i < n; i++)
		same = fake.calls[i] == want[i];
	CHECK(same);
	CHECK_EQ(fake.cpuidCount, 3u);
	CHECK_EQ(fake.cpuidLeaves[0], 6u);
	CHECK_EQ(fake.cpuidLeaves[1], 1u);
	CHECK_EQ(fake.cpuidLeaves[2], 5u);
	// Registration only after every check: the last two external calls.
	CHECK(fake.calls[n - 2] == HRegisterDispatch && fake.calls[n - 1] == HInitComplete);
}

TEST(pmgate_blocks_layout) {
	reset();
	std::memset(arenaBuf, 0xC3, sizeof arenaBuf);   // poison: the MONITOR lines must never be written
	CHECK(runRegister() == PmGateReason::None);
	const PmBlocks &b = arena.blocks;
	CHECK_EQ(b.lineBytes, 64u);
	CHECK_EQ(b.cpuCount, 24u);
	CHECK_EQ(b.tableCount, 1u);
	CHECK(b.blockStride == pmBlockStride(64));
	CHECK(b.blockStride == 6 * 64);   // MONITOR, header, 4 counter lines (224 bytes)
	CHECK(b.bytesUsed == pmArenaBytes(64, 24, 1));
	CHECK(b.bytesUsed == 9728);
	const uintptr_t base = reinterpret_cast<uintptr_t>(b.limits);
	CHECK(base % 64 == 0);
	CHECK(base >= reinterpret_cast<uintptr_t>(arenaBuf) && base < reinterpret_cast<uintptr_t>(arenaBuf) + 64);
	// The limits: alone in the first line, initialised to none.
	CHECK(latencyGetBus(*b.limits) == kDelayUnset && latencyGetInt(*b.limits) == kDelayUnset);
	CHECK(reinterpret_cast<uintptr_t>(b.tables) == base + 64);
	const uint8_t *limitsLine = reinterpret_cast<const uint8_t *>(b.limits);
	bool restZero = true;
	for (uint32_t i = sizeof(PmLatencyLimits); i < 64; i++)
		restZero = restZero && limitsLine[i] == 0;
	CHECK(restZero);
	// The shared table.
	const PmIdleTable &t = b.tables[0];
	CHECK_EQ(t.count, 3u);
	CHECK(t.states[0].method == CStateMethod::Halt && t.states[0].address == 0);   // revision 5: C1 by HLT
	CHECK(t.idle[0].exitLatencyNs == 1000 && t.idle[0].residencyNs == 2000);        // as parsed
	CHECK(t.states[1].method == CStateMethod::Port && t.states[1].address == 0x414);
	CHECK(t.states[2].method == CStateMethod::Port && t.states[2].address == 0x415);
	CHECK(t.idle[1].exitLatencyNs == 18000 && t.idle[1].residencyNs == 36000);
	CHECK(t.idle[2].exitLatencyNs == 350000 && t.idle[2].residencyNs == 700000);
	CHECK_EQ(t.bmStatusPortA, 0x800);
	CHECK_EQ(t.bmStatusPortB, 0);
	CHECK(reinterpret_cast<uintptr_t>(b.firstBlock) == base + 64 + pmRoundUp(sizeof(PmIdleTable), 64));
	for (uint32_t n = 0; n < kBenchCpus; n++) {
		const uint8_t *block = pmCpuBlock(b, n);
		CHECK(reinterpret_cast<uintptr_t>(block) % 64 == 0);
		bool poisoned = true;
		for (uint32_t i = 0; i < 64; i++)
			poisoned = poisoned && pmMonitorLine(b, n)[i] == 0xC3;
		CHECK(poisoned);
		const PmCpuHeader *h = pmCpuHeader(b, n);
		CHECK(reinterpret_cast<const uint8_t *>(h) == block + 64);
		CHECK(h->table == &b.tables[0]);
		CHECK(h->lcpu == reinterpret_cast<uintptr_t>(fake.lcpu[n]));
		const uint8_t *headerLine = reinterpret_cast<const uint8_t *>(h);
		bool headerRestZero = true;
		for (uint32_t i = sizeof(PmCpuHeader); i < 64; i++)
			headerRestZero = headerRestZero && headerLine[i] == 0;
		CHECK(headerRestZero);
		const PmCpuCounters *c = pmCpuCounters(b, n);
		CHECK(reinterpret_cast<const uint8_t *>(c) == block + 128);
		// Every byte of the counter lines is zero: the counters, the §5.7 statistics and the predictor's boot state.
		const uint8_t *counterLines = reinterpret_cast<const uint8_t *>(c);
		bool zero = true;
		for (uint64_t i = 0; i < b.blockStride - 128; i++)
			zero = zero && counterLines[i] == 0;
		CHECK(zero);
	}
	// The last block ends inside the buffer.
	CHECK(reinterpret_cast<uintptr_t>(pmCpuBlock(b, 23)) + b.blockStride <=
	      reinterpret_cast<uintptr_t>(arenaBuf) + sizeof arenaBuf);
}

TEST(pmgate_tables_shared_when_identical) {
	reset();
	fake.cstOfDevice[5] = CstAlt;    // CPU 5 (C005)
	fake.cstOfDevice[17] = CstAlt;   // CPU 17
	CHECK(runRegister() == PmGateReason::None);
	const PmBlocks &b = arena.blocks;
	CHECK_EQ(b.tableCount, 2u);
	CHECK_EQ(work.report.uniqueTables, 2u);
	const PmIdleTable *bench = pmCpuHeader(b, 0)->table;
	const PmIdleTable *alt = pmCpuHeader(b, 5)->table;
	CHECK(bench != alt);
	CHECK(pmCpuHeader(b, 17)->table == alt);
	for (uint32_t n = 0; n < kBenchCpus; n++)
		if (n != 5 && n != 17)
			CHECK(pmCpuHeader(b, n)->table == bench);
	CHECK(alt->idle[2].exitLatencyNs == 400000);
	CHECK(b.bytesUsed == pmArenaBytes(64, 24, 2));
}

TEST(pmgate_halt_cpu_gets_no_table) {
	reset();
	fake.devices[7].uid = 99;               // CPU 7 finds no device: the kernel's hlt
	fake.cstOfDevice[9] = CstNone;          // CPU 9's _CST evaluation fails: the same
	CHECK(runRegister() == PmGateReason::None);
	const PmBlocks &b = arena.blocks;
	CHECK(pmCpuHeader(b, 7)->table == nullptr);
	CHECK(pmCpuHeader(b, 9)->table == nullptr);
	CHECK(pmCpuHeader(b, 7)->lcpu == reinterpret_cast<uintptr_t>(fake.lcpu[7]));
	CHECK(pmCpuHeader(b, 8)->table != nullptr);
	CHECK_EQ(work.report.cpusWithoutTable, 2u);
	CHECK_EQ(work.report.cpusWithDeepState, 22u);
	CHECK_EQ(b.tableCount, 1u);
	uint32_t nub7 = work.nubOfCpu[7];
	CHECK(work.choices[nub7].source == CstSource::Halt);
	CHECK(work.choices[nub7].reason == CstHaltReason::NoDevice);
}

TEST(pmgate_provider_cst_used) {
	reset();
	fake.nubs[1].hasOwnCst = true;   // PR01 (CPU 2): the provider's own _CST wins
	CHECK(runRegister() == PmGateReason::None);
	CHECK(work.choices[1].source == CstSource::Provider);
	CHECK(pmCpuHeader(arena.blocks, 2)->table == pmCpuHeader(arena.blocks, 0)->table);
}

// ---- The drops on their own -----------------------------------------------------------------------------------------

TEST(pmgate_drop_fadt_type3) {
	reset();
	put32(fake.fadt, 112, 0x000084A5 | (1u << 20));   // HW_REDUCED_ACPI: type 3 goes, C1 and C2 stay
	CHECK(runRegister() == PmGateReason::None);
	const PmIdleTable *t = pmCpuHeader(arena.blocks, 0)->table;
	CHECK(t != nullptr);
	CHECK_EQ(t->count, 2u);
	CHECK(t->states[0].acpiType == 1 && t->states[1].acpiType == 2);
	CHECK_EQ(t->bmStatusPortA, 0);   // no type 3, no BM_STS read
	CHECK(work.fadt.type3Drop == Type3Drop::HwReduced);
}

TEST(pmgate_drop_mwait_c1_to_halt) {
	reset();
	fake.monitor = false;   // MWAIT unusable: the FFH C1 becomes HLT, the port states stay
	CHECK(runRegister() == PmGateReason::None);
	const PmIdleTable *t = pmCpuHeader(arena.blocks, 0)->table;
	CHECK(t != nullptr && t->count == 3);
	CHECK(t->states[0].method == CStateMethod::Halt);
	CHECK(t->states[0].address == 0);
	CHECK(t->states[2].method == CStateMethod::Port);
	CHECK(!work.report.caps.monitor);
	CHECK_EQ(work.drops[0].mwaitToHalt, 1u);
}

// §12 item 31: after the drops, state 0 is type 1. A table without one gets a HALT C1 at index 0.
static void checkHaltC1First(const PmIdleTable *t) {
	CHECK(t != nullptr);
	if (t == nullptr)
		return;
	CHECK_EQ(t->count, 3u);
	CHECK_EQ(t->states[0].acpiType, 1);
	CHECK(t->states[0].method == CStateMethod::Halt);
	CHECK_EQ(t->states[0].address, 0u);
	CHECK_EQ(t->idle[0].exitLatencyNs, 0u);
	CHECK(t->states[1].acpiType == 2 && t->states[1].address == 0x414);
	CHECK(t->states[2].acpiType == 3 && t->states[2].address == 0x415);
	// The BM_STS re-choice over this table never lands on type 3.
	Predictor p;
	std::memset(&p, 0, sizeof p);
	CHECK_EQ(selectState(t->idle, t->count, kLimitNone, kLimitNone, p, 2), 1u);
	CHECK_EQ(selectState(t->idle, t->count, 10000, kLimitNone, p, 2), 0u);
	CHECK_EQ(selectState(t->idle, t->count, kLimitNone, 0, p, 2), 0u);
}

TEST(pmgate_c1_inserted_when_cst_has_none) {
	reset();
	for (uint32_t i = 0; i < kBenchCpus; i++)
		fake.cstOfDevice[i] = CstNoC1;
	CHECK(runRegister() == PmGateReason::None);
	checkHaltC1First(pmCpuHeader(arena.blocks, 0)->table);
	CHECK_EQ(work.drops[0].haltC1Inserted, 1u);
	CHECK_EQ(work.report.uniqueTables, 1u);
	CHECK_EQ(work.report.cpusWithDeepState, 24u);
}

TEST(pmgate_c1_inserted_when_c1_dropped) {
	reset();
	fake.cstOfDevice[5] = CstC1Dropped;   // CPU 5 only: its own table, the others keep the bench's
	CHECK(runRegister() == PmGateReason::None);
	const uint32_t nub5 = work.nubOfCpu[5];
	CHECK(work.cstReports[nub5].verdicts[0] == CstVerdict::BadPort);
	checkHaltC1First(pmCpuHeader(arena.blocks, 5)->table);
	CHECK_EQ(work.drops[nub5].haltC1Inserted, 1u);
	CHECK_EQ(work.report.uniqueTables, 2u);
	const PmIdleTable *bench = pmCpuHeader(arena.blocks, 0)->table;
	CHECK(bench != nullptr && bench->states[0].method == CStateMethod::Halt);   // the bench C1, by HLT (rev 5)
	CHECK(bench != nullptr && bench->idle[0].exitLatencyNs == 1000);
	CHECK_EQ(work.drops[0].haltC1Inserted, 0u);
	// With the FADT's type-3 drop too: HALT C1 and C2.
	reset();
	fake.cstOfDevice[5] = CstC1Dropped;
	put32(fake.fadt, 112, 0x000084A5 | (1u << 20));
	CHECK(runRegister() == PmGateReason::None);
	const PmIdleTable *t = pmCpuHeader(arena.blocks, 5)->table;
	CHECK(t != nullptr && t->count == 2 && t->states[0].acpiType == 1 && t->states[1].acpiType == 2);
}

TEST(pmgate_drop_no_arat_alone) {
	reset();
	fake.arat = false;
	expectRefusal(refusedWith(), PmGateReason::NoDeepState);
	for (uint32_t i = 0; i < kBenchCpus; i++) {
		CHECK_EQ(work.drops[i].noArat, 2u);   // types 2 and 3
		CHECK_EQ(work.tables[i].count, 1u);   // C1 stays
	}
	CHECK_EQ(work.report.cpusWithDeepState, 0u);
}

TEST(pmgate_line_size_from_leaf5) {
	reset();
	fake.leaf5Ebx = 128;
	CHECK(runRegister() == PmGateReason::None);
	CHECK_EQ(arena.blocks.lineBytes, 128u);
	CHECK(arena.blocks.blockStride == 128 * 4);   // MONITOR, header, 2 counter lines
	CHECK(reinterpret_cast<uintptr_t>(arena.blocks.limits) % 128 == 0);
	CHECK(reinterpret_cast<uintptr_t>(pmCpuBlock(arena.blocks, 3)) % 128 == 0);
	CHECK_EQ(monitorLineBytes(0), 64u);
	CHECK_EQ(monitorLineBytes(32), 64u);
	CHECK_EQ(monitorLineBytes(64), 64u);
	CHECK_EQ(monitorLineBytes(65), 128u);
	CHECK_EQ(monitorLineBytes(0x00400040), 64u);   // only bits 15:0
	CHECK_EQ(monitorLineBytes(0xFFFF), 65536u);
}

// ---- Every refusal --------------------------------------------------------------------------------------------------

TEST(pmgate_refuse_platform_wait) {
	reset();
	fake.platformFound = false;
	expectRefusal(refusedWith(), PmGateReason::PlatformWait);
	CHECK_EQ(fake.hookCount[HWaitQuiet], 0u);
	CHECK_EQ(fake.hookCount[HCollectCpus], 0u);
	CHECK(checkOf(PmGateCheck::Platform) == PmCheckResult::Failed);
}

TEST(pmgate_refuse_fadt_unreadable) {
	reset();
	fake.fadtReadable = false;
	expectRefusal(refusedWith(), PmGateReason::FadtUnreadable);
	CHECK_EQ(fake.hookCount[HRegisterAddr], 0u);
	reset();
	std::memcpy(fake.fadt, "FACX", 4);   // read, but not a FADT
	expectRefusal(refusedWith(), PmGateReason::FadtUnreadable);
}

TEST(pmgate_refuse_fadt_cst_cnt) {
	reset();
	fake.fadt[95] = 0xE3;
	expectRefusal(refusedWith(), PmGateReason::FadtCstCnt);
	CHECK(checkOf(PmGateCheck::Fadt) == PmCheckResult::Failed);
}

TEST(pmgate_refuse_shape_pmkextregister) {
	reset();
	fake.codeRegister[6] = 0x65;   // cmp edi, 0x65: another build's version
	expectRefusal(refusedWith(), PmGateReason::ShapePmKextRegister);
	CHECK_EQ(fake.hookCount[HRegisterCallbacks], 0u);   // no PM call at all (C7, first build)
	CHECK_EQ(fake.hookCount[HReadPointer], 0u);
}

TEST(pmgate_refuse_shape_pmcpucontrol) {
	reset();
	fake.codeControl[19] = 0x48;   // jmp [rax+0x48]: another field
	expectRefusal(refusedWith(), PmGateReason::ShapePmCPUControl);
	CHECK_EQ(fake.hookCount[HRegisterCallbacks], 0u);   // C7, second build
	reset();
	fake.pins.controlDispatchMask = 1;   // the pin has no such mask
	expectRefusal(refusedWith(), PmGateReason::ShapePmCPUControl);
}

TEST(pmgate_masked_bytes_dont_count) {
	reset();
	// Another KC layout moves pmDispatch: the disp32 is masked, so the shape still matches, and the new target is
	// checked against __common instead.
	putDisp(fake.codeControl, kMasksControl[0], kAddrControl, kDispatchAddr + 0x40);
	putDisp(fake.codeInit, kMasksInit[0], kAddrInitComplete, kDispatchAddr + 0x40);
	CHECK(runRegister() == PmGateReason::None);
	CHECK(work.dispatchAddr == kDispatchAddr + 0x40);
}

TEST(pmgate_refuse_common_section) {
	reset();
	fake.commonFound = false;
	expectRefusal(refusedWith(), PmGateReason::CommonSection);
	reset();
	fake.commonSize = 0;   // slideSection refuses an empty section
	expectRefusal(refusedWith(), PmGateReason::CommonSection);
	CHECK_EQ(fake.hookCount[HReadPointer], 0u);
}

TEST(pmgate_refuse_dispatch_outside_common) {
	reset();
	putDisp(fake.codeControl, kMasksControl[0], kAddrControl, kCommonStart - 8);
	expectRefusal(refusedWith(), PmGateReason::DispatchOutsideCommon);
	CHECK_EQ(fake.hookCount[HReadPointer], 0u);   // never read outside the section
	reset();
	putDisp(fake.codeControl, kMasksControl[0], kAddrControl, kDispatchAddr + 4);   // misaligned
	expectRefusal(refusedWith(), PmGateReason::DispatchOutsideCommon);
	reset();
	putDisp(fake.codeControl, kMasksControl[0], kAddrControl, kCommonStart + kCommonSize - 4);   // straddles the end
	expectRefusal(refusedWith(), PmGateReason::DispatchOutsideCommon);
}

TEST(pmgate_refuse_dispatch_set_step2) {
	reset();
	fake.dispatchValue[0] = 0xffffff8001234560ull;
	expectRefusal(refusedWith(), PmGateReason::DispatchSet);
	CHECK_EQ(fake.hookCount[HXcpm], 0u);
	CHECK(checkOf(PmGateCheck::DispatchNull) == PmCheckResult::Failed);
}

TEST(pmgate_refuse_xcpm) {
	reset();
	fake.xcpm = 1;
	expectRefusal(refusedWith(), PmGateReason::XcpmModeNonZero);
	reset();
	fake.xcpmReadable = false;
	expectRefusal(refusedWith(), PmGateReason::XcpmModeUnreadable);
	CHECK_EQ(fake.hookCount[HRealNcpus], 0u);
}

TEST(pmgate_refuse_cpu_set_gap) {
	reset();
	fake.nubCount = 23;   // one processor nub missing
	expectRefusal(refusedWith(), PmGateReason::CpuSetCount);
	CHECK_EQ(fake.hookCount[HRegisterCallbacks], 0u);   // checked before any callback exists
	reset();
	fake.ncpus = 25;
	expectRefusal(refusedWith(), PmGateReason::CpuSetCount);
	reset();
	fake.ncpus = 0;
	expectRefusal(refusedWith(), PmGateReason::CpuSetCount);
	CHECK_EQ(fake.hookCount[HApicId], 0u);
}

TEST(pmgate_refuse_cpu_set_more_than_max) {
	reset();
	fake.nubCount = kMaxCpus + 3;   // the hook reports more nubs than the work area holds
	fake.ncpus = kMaxCpus + 3;
	expectRefusal(refusedWith(), PmGateReason::CpuSetCount);
	CHECK_EQ(work.report.nubs, kMaxCpus + 3);
}

TEST(pmgate_refuse_cpu_set_duplicate) {
	reset();
	fake.nubs[14].number = 3;   // PR0E (CPU 5) claims CPU 3 too, as PR0D does
	fake.nubs[14].processorId = 3;
	fake.nubs[14].lapic = 3;
	expectRefusal(refusedWith(), PmGateReason::CpuSetDuplicate);
}

TEST(pmgate_refuse_cpu_set_out_of_range) {
	reset();
	fake.nubs[4].number = 24;
	expectRefusal(refusedWith(), PmGateReason::CpuSetOutOfRange);
}

TEST(pmgate_refuse_cpu_set_apic) {
	reset();
	fake.apicOverride = 16;   // ml_get_apicid(16) disagrees with PR08's processor-lapic
	expectRefusal(refusedWith(), PmGateReason::CpuSetApic);
}

TEST(pmgate_refuse_cpu_set_properties) {
	reset();
	fake.nubs[0].propsOk = false;
	expectRefusal(refusedWith(), PmGateReason::CpuSetProperties);
}

TEST(pmgate_refuse_inactive_before_callbacks) {
	reset();
	fake.inactiveAtCall = 1;
	expectRefusal(refusedWith(), PmGateReason::InactiveBeforeCallbacks);
	CHECK_EQ(fake.hookCount[HRegisterCallbacks], 0u);
}

TEST(pmgate_refuse_shape_setpop) {
	reset();
	fake.codeSetPop[17] = 0x16;   // stores rtcPop somewhere else
	expectRefusal(refusedWith(), PmGateReason::ShapeSetPop);
	CHECK_EQ(fake.hookCount[HRegisterCallbacks], 1u);   // after the callbacks-only call (C7, third build)
	CHECK_EQ(fake.hookCount[HGetLcpu], 0u);
	reset();
	fake.callbackSetPop = 0;   // the slot is NULL
	expectRefusal(refusedWith(), PmGateReason::ShapeSetPop);
	reset();
	fake.callbackSetPop = 0xffffff80003eb000ull;   // unreadable
	expectRefusal(refusedWith(), PmGateReason::ShapeSetPop);
}

TEST(pmgate_refuse_shape_getlcpu) {
	reset();
	fake.codeGetLcpu[10] = 0x98;   // lea rax,[rdi+0x1598]
	expectRefusal(refusedWith(), PmGateReason::ShapeGetLcpu);
	CHECK_EQ(fake.hookCount[HGetLcpu], 0u);
}

TEST(pmgate_refuse_shape_initcomplete) {
	reset();
	fake.codeInit[21] = 0x02;   // stores 2
	expectRefusal(refusedWith(), PmGateReason::ShapeInitComplete);
	reset();
	fake.pins.initCompleteInitDoneMask = 2;   // the pin has no such mask
	expectRefusal(refusedWith(), PmGateReason::ShapeInitComplete);
}

// C7's three fail-closed builds (§8 C7, §12 item 29): the code is the kernel's, one expected digest is flipped.
TEST(pmgate_c7_flipped_digest) {
	reset();
	const ShapePin flipped = pinWithFlippedDigest(fake.pinRegister);
	CHECK(pinWellFormed(flipped));
	CHECK(flipped.sha256[0] != fake.pinRegister.sha256[0]);
	CHECK(std::memcmp(flipped.sha256 + 1, fake.pinRegister.sha256 + 1, sizeof flipped.sha256 - 1) == 0);
	CHECK(flipped.length == fake.pinRegister.length && flipped.masks == fake.pinRegister.masks);
	CHECK(flipped.maskCount == fake.pinRegister.maskCount && flipped.name == fake.pinRegister.name);
	CHECK(pinWithFlippedDigest(flipped).sha256[0] == fake.pinRegister.sha256[0]);

	// c7-pmkextregister: refused before any PM call.
	reset();
	const ShapePin c7Register = pinWithFlippedDigest(fake.pinRegister);
	fake.pins.pmKextRegister = &c7Register;
	expectRefusal(refusedWith(), PmGateReason::ShapePmKextRegister);
	CHECK_EQ(fake.hookCount[HRegisterCallbacks], 0u);
	CHECK(checkOf(PmGateCheck::ShapePmKextRegister) == PmCheckResult::Failed);

	// c7-pmcpucontrol: refused before any PM call.
	reset();
	const ShapePin c7Control = pinWithFlippedDigest(fake.pinControl);
	fake.pins.pmCPUControl = &c7Control;
	expectRefusal(refusedWith(), PmGateReason::ShapePmCPUControl);
	CHECK_EQ(fake.hookCount[HRegisterCallbacks], 0u);
	CHECK(checkOf(PmGateCheck::ShapePmCPUControl) == PmCheckResult::Failed);

	// c7-setpop: refused after the callbacks-only call, before GetLCPU.
	reset();
	const ShapePin c7SetPop = pinWithFlippedDigest(fake.pinSetPop);
	fake.pins.setPop = &c7SetPop;
	expectRefusal(refusedWith(), PmGateReason::ShapeSetPop);
	CHECK_EQ(fake.hookCount[HRegisterCallbacks], 1u);
	CHECK_EQ(fake.hookCount[HGetLcpu], 0u);
	CHECK(checkOf(PmGateCheck::ShapeSetPop) == PmCheckResult::Failed);
}

TEST(pmgate_refuse_initcomplete_targets) {
	reset();
	putDisp(fake.codeInit, kMasksInit[0], kAddrInitComplete, kDispatchAddr + 8);   // reads something else
	expectRefusal(refusedWith(), PmGateReason::InitCompleteDispatch);
	CHECK(checkOf(PmGateCheck::InitCompleteTargets) == PmCheckResult::Failed);
	reset();
	putDisp(fake.codeInit, kMasksInit[1], kAddrInitComplete, kCommonStart + kCommonSize);   // past __common
	expectRefusal(refusedWith(), PmGateReason::InitDoneOutsideCommon);
	reset();
	putDisp(fake.codeInit, kMasksInit[1], kAddrInitComplete, kInitDoneAddr + 2);   // not 4-aligned
	expectRefusal(refusedWith(), PmGateReason::InitDoneOutsideCommon);
	CHECK_EQ(fake.hookCount[HGetLcpu], 0u);
}

TEST(pmgate_refuse_lcpu_null) {
	reset();
	fake.lcpuNullCpu = 13;
	expectRefusal(refusedWith(), PmGateReason::LcpuNull);
	CHECK_EQ(fake.hookCount[HCpuid], 0u);
}

TEST(pmgate_refuse_lcpu_cpu_num) {
	reset();
	fake.lcpuWrongCpu = 22;
	expectRefusal(refusedWith(), PmGateReason::LcpuCpuNum);
}

TEST(pmgate_refuse_no_cst_anywhere) {
	reset();
	for (uint32_t i = 0; i < kBenchCpus; i++)
		fake.devices[i].hasCst = false;
	expectRefusal(refusedWith(), PmGateReason::NoDeepState);
	CHECK_EQ(fake.hookCount[HEvalCst], 0u);
	reset();
	fake.deviceCount = 0;
	expectRefusal(refusedWith(), PmGateReason::NoDeepState);
}

TEST(pmgate_refuse_no_cpu_nubs) {
	// No AppleACPICPU at all: the CPU set is refused before the FADT is read (CPU 0's provider doesn't exist).
	reset();
	fake.nubCount = 0;
	expectRefusal(refusedWith(), PmGateReason::CpuSetCount);
	CHECK(checkOf(PmGateCheck::CpuSet) == PmCheckResult::Failed);
	CHECK(checkOf(PmGateCheck::Fadt) == PmCheckResult::NotRun);
	CHECK_EQ(fake.hookCount[HReadFadt], 0u);
	CHECK_EQ(fake.hookCount[HCollectDevices], 1u);   // still collected: CStatesGate reports the ACPI0007 count
	CHECK_EQ(work.report.devices, 24u);
	CHECK_EQ(fake.hookCount[HEvalCst], 0u);
	CHECK_EQ(fake.hookCount[HRegisterAddr], 0u);
	CHECK_EQ(fake.hookCount[HRegisterCallbacks], 0u);
	CHECK_EQ(work.report.nubs, 0u);
	// The dry run stops at the same point.
	reset();
	fake.nubCount = 0;
	expectRefusal(runDry(), PmGateReason::CpuSetCount);
	CHECK_EQ(fake.hookCount[HReadFadt], 0u);
}

TEST(pmgate_refuse_all_dropped_by_fadt) {
	reset();
	for (uint32_t i = 0; i < kBenchCpus; i++)
		fake.cstOfDevice[i] = CstC1C3;
	fake.fadt[88] = 2;   // PM1_EVT_LEN 2: no 16-bit status register, type 3 goes
	expectRefusal(refusedWith(), PmGateReason::NoDeepState);
	CHECK(work.fadt.type3Drop == Type3Drop::Pm1EvtLen);
}

TEST(pmgate_refuse_all_dropped_by_mwait) {
	reset();
	for (uint32_t i = 0; i < kBenchCpus; i++)
		fake.cstOfDevice[i] = CstFfhDeep;   // C2/C3 by MWAIT hints leaf 5 EDX 0x11 doesn't offer
	expectRefusal(refusedWith(), PmGateReason::NoDeepState);
	CHECK_EQ(work.drops[0].mwaitDropped, 2u);
	CHECK(checkOf(PmGateCheck::DeepState) == PmCheckResult::Failed);
}

TEST(pmgate_refuse_block_buffer) {
	reset();
	arena.size = pmArenaBytes(64, 24, 1) - 1;   // even an aligned buffer would be one byte short
	expectRefusal(refusedWith(), PmGateReason::BlockBuffer);
	reset();
	arena.bytes = nullptr;
	expectRefusal(refusedWith(), PmGateReason::BlockBuffer);
	reset();
	arena.bytes = arenaBuf + 1;   // misaligned: the base moves up 63 bytes
	arena.size = pmArenaBytes(64, 24, 1) + 62;
	expectRefusal(refusedWith(), PmGateReason::BlockBuffer);
	CHECK_EQ(fake.hookCount[HInactive], 1u);   // stopped before step 11
	CHECK_EQ(fake.hookCount[HPublishBlocks], 0u);   // no blocks, nothing published
}

TEST(pmgate_block_buffer_exact_fit) {
	reset();
	arena.bytes = arenaBuf + 1;
	arena.size = pmArenaBytes(64, 24, 1) + 63;
	CHECK(runRegister() == PmGateReason::None);
	CHECK(reinterpret_cast<uintptr_t>(arena.blocks.limits) == reinterpret_cast<uintptr_t>(arenaBuf) + 64);
}

TEST(pmgate_refuse_inactive_before_register) {
	reset();
	fake.inactiveAtCall = 2;
	expectRefusal(refusedWith(), PmGateReason::InactiveBeforeRegister);
	CHECK_EQ(fake.hookCount[HRegisterCallbacks], 1u);
	CHECK(checkOf(PmGateCheck::ServiceActiveLate) == PmCheckResult::Failed);
	// The blocks were built and published before step 11, so ioreg still shows the tables; nothing registered.
	CHECK_EQ(fake.hookCount[HPublishBlocks], 1u);
	CHECK(fake.published.firstBlock == arena.blocks.firstBlock);
}

TEST(pmgate_refuse_dispatch_set_step11) {
	reset();
	fake.dispatchValue[1] = 0xffffff7f80001000ull;   // a third party registered in the window
	expectRefusal(refusedWith(), PmGateReason::DispatchSetLate);
	CHECK_EQ(fake.pointerReadCount, 2u);
	CHECK(checkOf(PmGateCheck::DispatchNull) == PmCheckResult::Passed);
	CHECK(checkOf(PmGateCheck::DispatchNullLate) == PmCheckResult::Failed);
}

// ---- start(): the claim and the thread ------------------------------------------------------------------------------

TEST(pmgate_claim_single_instance) {
	uint32_t claim = kPmClaimFree;
	CHECK(claimPmInstance(claim));
	CHECK_EQ(claim, kPmClaimOwned);
	CHECK(!claimPmInstance(claim));
	CHECK(!claimPmInstance(claim));
	CHECK_EQ(claim, kPmClaimOwned);
}

TEST(pmgate_start_and_decline) {
	reset();
	uint32_t claim = kPmClaimFree;
	PmPlatform p = platform();
	CHECK(startPmGate(p, claim) == PmStart::Started);
	CHECK_EQ(fake.hookCount[HStartThread], 1u);
	CHECK_EQ(fake.phaseCount, 1u);
	CHECK(fake.phases[0] == PmGatePhase::WaitingForPlatform);
	CHECK_EQ(fake.refusalCount, 0u);
	// A second instance declines without a thread, a phase or a refusal of its own.
	CHECK(startPmGate(p, claim) == PmStart::Declined);
	CHECK_EQ(fake.hookCount[HStartThread], 1u);
	CHECK_EQ(fake.phaseCount, 1u);
	CHECK_EQ(fake.refusalCount, 0u);
	CHECK_EQ(fake.logCount[static_cast<uint32_t>(PmGateLogKind::Declined)], 1u);
	CHECK_EQ(faults(), 0u);
}

TEST(pmgate_start_thread_failure) {
	reset();
	fake.threadStarts = false;
	uint32_t claim = kPmClaimFree;
	PmPlatform p = platform();
	CHECK(startPmGate(p, claim) == PmStart::Refused);
	CHECK(fake.phases[0] == PmGatePhase::WaitingForPlatform);   // set before the thread starts
	CHECK(fake.phases[fake.phaseCount - 1] == PmGatePhase::Refused);
	CHECK_EQ(faults(), 1u);
	CHECK(fake.faultReason == PmGateReason::ThreadStart);
	CHECK_EQ(fake.faultIndex, kPmNoCheck);   // no check ran: the fault line names none
	CHECK_EQ(fake.refusalCount, 1u);
	CHECK(fake.refusal == PmGateReason::ThreadStart);
	CHECK_EQ(fake.hookCount[HWaitPlatform], 0u);
	// The claim stays taken after a refusal: no second instance tries.
	CHECK(!claimPmInstance(claim));
	CHECK(startPmGate(p, claim) == PmStart::Declined);
	CHECK_EQ(fake.hookCount[HStartThread], 1u);
}

// ---- The C0 dry run --------------------------------------------------------------------------------------------------

TEST(pmgate_dry_run_bench) {
	reset();
	// platform(true) has no registerDispatch at all: calling it would crash the test.
	CHECK(runDry() == PmGateReason::None);
	CHECK_EQ(fake.hookCount[HRegisterDispatch], 0u);
	CHECK_EQ(fake.hookCount[HInitComplete], 0u);
	CHECK_EQ(fake.hookCount[HPublishBlocks], 1u);       // at the same point as the registering gate (S2)
	CHECK(fake.published.firstBlock == arena.blocks.firstBlock);
	CHECK_EQ(fake.hookCount[HRegisterCallbacks], 1u);   // step 4's callbacks-only call is included
	CHECK_EQ(fake.hookCount[HInactive], 1u);            // step 11's checks don't run
	CHECK_EQ(fake.pointerReadCount, 1u);
	CHECK_EQ(fake.hookCount[HKernelUuid], 1u);
	CHECK(!work.report.registered);
	CHECK_EQ(fake.registeredCount, 0u);
	CHECK_EQ(fake.refusalCount, 0u);
	CHECK_EQ(faults(), 0u);
	CHECK(fake.phases[fake.phaseCount - 1] == PmGatePhase::DryRunComplete);
	CHECK_EQ(fake.logCount[static_cast<uint32_t>(PmGateLogKind::DryRun)], 1u);
	CHECK_EQ(fake.logCount[static_cast<uint32_t>(PmGateLogKind::Registered)], 0u);
	// Every check through step 10 passed; step 11's didn't run; kern.uuid matched.
	for (uint32_t c = 0; c <= static_cast<uint32_t>(PmGateCheck::Blocks); c++)
		CHECK(work.report.checks[c] == PmCheckResult::Passed);
	CHECK(checkOf(PmGateCheck::ServiceActiveLate) == PmCheckResult::NotRun);
	CHECK(checkOf(PmGateCheck::DispatchNullLate) == PmCheckResult::NotRun);
	CHECK(checkOf(PmGateCheck::KernelUuid) == PmCheckResult::Passed);
	// What C0 logs and shows: the map, the tables, the FADT.
	CHECK_EQ(fake.logCount[static_cast<uint32_t>(PmGateLogKind::CpuNub)], 24u);
	CHECK_EQ(work.report.uniqueTables, 1u);
	CHECK_EQ(work.fadt.pm1aStatusPort, 0x800);
	CHECK_EQ(work.fadt.cstCnt, 0);
	// The blocks are built (C0 covers the table build), and nothing is reachable from the kernel.
	CHECK(pmCpuHeader(arena.blocks, 23)->lcpu == reinterpret_cast<uintptr_t>(fake.lcpu[23]));
}

TEST(pmgate_dry_run_uuid_reported_not_refused) {
	reset();
	fake.uuid = "1291D44A";   // the prefix alone isn't a match
	CHECK(runDry() == PmGateReason::None);
	CHECK(checkOf(PmGateCheck::KernelUuid) == PmCheckResult::Failed);
	CHECK_EQ(fake.refusalCount, 0u);
	CHECK_EQ(faults(), 0u);
	CHECK(fake.phases[fake.phaseCount - 1] == PmGatePhase::DryRunComplete);
}

TEST(pmgate_dry_run_stops_at_first_failure) {
	reset();
	fake.codeRegister[6] = 0x65;   // a step-1 mismatch must never reach the callbacks-only call
	expectRefusal(runDry(), PmGateReason::ShapePmKextRegister);
	CHECK_EQ(fake.hookCount[HRegisterCallbacks], 0u);
	CHECK(checkOf(PmGateCheck::ShapePmKextRegister) == PmCheckResult::Failed);
	CHECK(checkOf(PmGateCheck::ShapePmCPUControl) == PmCheckResult::NotRun);
	CHECK(checkOf(PmGateCheck::Blocks) == PmCheckResult::NotRun);
	// kern.uuid is still compared and reported, so a failing dry run says which kernel it met.
	CHECK(checkOf(PmGateCheck::KernelUuid) == PmCheckResult::Passed);
	CHECK_EQ(fake.hookCount[HKernelUuid], 1u);
	CHECK_EQ(fake.logCount[static_cast<uint32_t>(PmGateLogKind::DryRun)], 0u);
	reset();
	fake.lcpuNullCpu = 0;
	expectRefusal(runDry(), PmGateReason::LcpuNull);
	CHECK_EQ(fake.hookCount[HRegisterCallbacks], 1u);
}

// ---- The PM1 registers, read once and only read (§5.2 step 5, §5.5 BM_RLD, §5.7) ----------------------------------

TEST(pmgate_pm1_read_once_bench) {
	reset();
	fake.portValue[0] = 0x0011;   // BM_STS and TMR_STS set
	fake.portValue[2] = 0x0003;   // SCI_EN and BM_RLD
	CHECK(runRegister() == PmGateReason::None);
	CHECK_EQ(fake.hookCount[HReadPort], 2u);
	CHECK_EQ(fake.portReads[0], 0x800);
	CHECK_EQ(fake.portReads[1], 0x804);
	const PmPm1Registers &r = work.report.pm1;
	CHECK(r.statusARead && !r.statusBRead && r.controlRead);
	CHECK_EQ(r.statusA, 0x0011);
	CHECK_EQ(r.statusB, 0);
	CHECK_EQ(r.control, 0x0003);
	CHECK((r.statusA & kPm1StatusBmSts) != 0);
	CHECK((r.control & kPm1ControlBmRld) != 0);
	CHECK_EQ(fake.logCount[static_cast<uint32_t>(PmGateLogKind::Pm1)], 1u);
	CHECK(fake.pm1Line.a == (0x0011u | 1u << 16));
	CHECK(fake.pm1Line.b == 0);
	CHECK(fake.pm1Line.c == (0x0003u | 1u << 16));
}

TEST(pmgate_pm1_reads_pm1b_when_present) {
	reset();
	put32(fake.fadt, 60, 0x900);   // PM1b_EVT_BLK (32-bit; X_PM1b is 0)
	fake.portValue[1] = 0x0010;
	CHECK(runRegister() == PmGateReason::None);
	CHECK_EQ(fake.hookCount[HReadPort], 3u);
	CHECK_EQ(fake.portReads[0], 0x800);
	CHECK_EQ(fake.portReads[1], 0x900);
	CHECK_EQ(fake.portReads[2], 0x804);
	CHECK(work.report.pm1.statusBRead);
	CHECK_EQ(work.report.pm1.statusB, 0x0010);
	CHECK(fake.pm1Line.b == (0x0010u | 1u << 16));
}

TEST(pmgate_pm1_not_read_without_a_readable_fadt) {
	reset();
	fake.fadtReadable = false;
	expectRefusal(refusedWith(), PmGateReason::FadtUnreadable);
	CHECK_EQ(fake.hookCount[HReadPort], 0u);
	CHECK_EQ(fake.logCount[static_cast<uint32_t>(PmGateLogKind::Pm1)], 0u);
	CHECK(!work.report.pm1.statusARead && !work.report.pm1.controlRead);
}

TEST(pmgate_pm1_logged_before_cst_cnt_refusal) {
	// C0 wants BM_RLD in the log even when the FADT then refuses.
	reset();
	fake.fadt[95] = 0xE3;
	expectRefusal(refusedWith(), PmGateReason::FadtCstCnt);
	CHECK_EQ(fake.hookCount[HReadPort], 2u);
	CHECK_EQ(fake.logCount[static_cast<uint32_t>(PmGateLogKind::Pm1)], 1u);
}

TEST(pmgate_pm1_no_port_no_read) {
	// PM1a not SystemIO: no status port; the control port is still SystemIO here.
	reset();
	fake.fadt[148] = 0x00;   // X_PM1a_EVT_BLK in system memory
	CHECK(runRegister() == PmGateReason::None);   // type 3 is dropped; C2 is still deep
	CHECK_EQ(fake.hookCount[HReadPort], 1u);
	CHECK_EQ(fake.portReads[0], 0x804);
	CHECK(!work.report.pm1.statusARead);
	CHECK(fake.pm1Line.a == 0);
}

TEST(pmgate_pm1_dry_run_reads_too) {
	reset();
	fake.portValue[2] = 0x0001;
	CHECK(runDry() == PmGateReason::None);
	CHECK_EQ(fake.hookCount[HReadPort], 2u);
	CHECK(work.report.pm1.controlRead);
	CHECK((work.report.pm1.control & kPm1ControlBmRld) == 0);
}

TEST(pmgate_check_strings) {
	for (uint32_t i = 0; i < kPmGateCheckCount; i++) {
		const char *s = pmGateCheckString(static_cast<PmGateCheck>(i));
		CHECK(s != nullptr && s[0] != '\0');
		for (uint32_t j = 0; j < i; j++)
			CHECK(std::strcmp(s, pmGateCheckString(static_cast<PmGateCheck>(j))) != 0);
	}
	CHECK(std::strcmp(pmGateCheckString(PmGateCheck::Platform), "platform") == 0);
	CHECK(std::strcmp(pmGateCheckString(PmGateCheck::KernelUuid), "kernel-uuid") == 0);
	CHECK(std::strcmp(pmGateCheckString(PmGateCheck::Count), "unknown") == 0);
	CHECK(std::strcmp(pmCheckResultString(PmCheckResult::NotRun), "not run") == 0);
	CHECK(std::strcmp(pmCheckResultString(PmCheckResult::Passed), "passed") == 0);
	CHECK(std::strcmp(pmCheckResultString(PmCheckResult::Failed), "failed") == 0);
	CHECK(std::strcmp(pmCheckResultString(static_cast<PmCheckResult>(9)), "unknown") == 0);
}

// ---- Pure helpers ---------------------------------------------------------------------------------------------------

TEST(pmgate_reason_strings) {
	for (uint32_t i = 0; i < kPmGateReasonCount; i++) {
		const char *s = pmGateReasonString(static_cast<PmGateReason>(i));
		CHECK(s != nullptr && s[0] != '\0');
		for (uint32_t j = 0; j < i; j++)
			CHECK(std::strcmp(s, pmGateReasonString(static_cast<PmGateReason>(j))) != 0);
	}
	CHECK(std::strcmp(pmGateReasonString(PmGateReason::None), "none") == 0);
	CHECK(std::strcmp(pmGateReasonString(PmGateReason::NoDeepState), "no-deep-state") == 0);
	CHECK(std::strcmp(pmGateReasonString(PmGateReason::WorkerMemory), "worker-memory") == 0);
	CHECK(std::strcmp(pmGateReasonString(PmGateReason::Count), "unknown") == 0);
	CHECK(std::strcmp(pmGateReasonString(static_cast<PmGateReason>(200)), "unknown") == 0);
	for (uint32_t i = 0; i < kPmGatePhaseCount; i++) {
		const char *s = pmGatePhaseString(static_cast<PmGatePhase>(i));
		CHECK(s != nullptr && s[0] != '\0');
		for (uint32_t j = 0; j < i; j++)
			CHECK(std::strcmp(s, pmGatePhaseString(static_cast<PmGatePhase>(j))) != 0);
	}
	CHECK(std::strcmp(pmGatePhaseString(PmGatePhase::WaitingForPlatform), "waiting for platform") == 0);
}

TEST(pmgate_kernel_uuid_exact) {
	const char *pinned = "1291D44A-C0CD-3AC7-A9E4-CA2749B33959";
	CHECK(std::strcmp(kPinnedKernelUuid, pinned) == 0);
	CHECK(kernelUuidMatchesPin(pinned, 36));
	CHECK(!kernelUuidMatchesPin(pinned, 35));
	CHECK(!kernelUuidMatchesPin("1291D44A", 8));
	CHECK(!kernelUuidMatchesPin("1291D44A-C0CD-3AC7-A9E4-CA2749B33958", 36));
	CHECK(!kernelUuidMatchesPin("1291d44a-c0cd-3ac7-a9e4-ca2749b33959", 36));   // kern.uuid is upper case
	CHECK(!kernelUuidMatchesPin("1291D44A-C0CD-3AC7-A9E4-CA2749B339590", 37));
	CHECK(!kernelUuidMatchesPin(nullptr, 36));
	CHECK(!kernelUuidMatchesPin(nullptr, 0));
}

TEST(pmgate_drop_states_of_type) {
	CStateTable t {};
	t.count = 4;
	t.states[0] = {1, CStateMethod::Mwait, 0, 1, 0};
	t.states[1] = {3, CStateMethod::Port, 0x415, 350, 0};
	t.states[2] = {2, CStateMethod::Port, 0x414, 400, 0};
	t.states[3] = {3, CStateMethod::Port, 0x416, 500, 0};
	CHECK_EQ(dropStatesOfType(t, 3), 2u);
	CHECK_EQ(t.count, 2u);
	CHECK(t.states[0].acpiType == 1 && t.states[1].acpiType == 2 && t.states[1].latencyUs == 400);
	CHECK_EQ(dropStatesOfType(t, 3), 0u);
	t.count = 99;   // a corrupt count is clamped, not overrun
	CHECK(dropStatesOfType(t, 7) == 0 && t.count == kMaxCStates);
}

TEST(pmgate_dry_run_wrong_kernel) {
	reset();
	fake.uuid = "00000000-0000-0000-0000-000000000000";
	fake.codeControl[19] = 0x48;   // another kernel: the shapes differ too
	expectRefusal(runDry(), PmGateReason::ShapePmCPUControl);
	CHECK(checkOf(PmGateCheck::KernelUuid) == PmCheckResult::Failed);
	CHECK_EQ(fake.hookCount[HRegisterCallbacks], 0u);
}

TEST(pmgate_same_table) {
	CStateTable a {}, b {};
	a.count = b.count = 2;
	a.states[0] = b.states[0] = {1, CStateMethod::Mwait, 0, 1, 0};
	a.states[1] = b.states[1] = {2, CStateMethod::Port, 0x414, 18, 0};
	std::memset(reinterpret_cast<uint8_t *>(&b.states[1]) + 2, 0x77, 6);   // padding after method differs
	b.states[1].address = 0x414;
	CHECK(sameCStateTable(a, b));
	b.states[1].powerMw = 1;
	CHECK(!sameCStateTable(a, b));
	b.states[1].powerMw = 0;
	b.count = 1;
	CHECK(!sameCStateTable(a, b));
	a.count = b.count = 0;
	a.states[0].latencyUs = 9;   // beyond count: ignored
	CHECK(sameCStateTable(a, b));
	a.count = b.count = kMaxCStates + 1;   // a corrupt count never matches
	CHECK(!sameCStateTable(a, b));
}

TEST(pmgate_arena_bytes) {
	static_assert(sizeof(PmCpuCounters) == 224, "8 usage, 8 time, 8 step-downs, 3 statistics, 8 miss counters");
	static_assert(sizeof(Predictor) == kMaxCStates, "one byte per state");
	static_assert(offsetof(PmCpuCounters, predictor) == 216, "the predictor after the 27 counters");
	static_assert(pmBlockStride(64) == 384, "MONITOR, header, 4 counter lines");
	static_assert(pmArenaBytes(64, 24, 1) == 64 + 448 + 24 * 384, "the bench");
	CHECK(pmArenaBytes(64, 24, 1) == 9728);
	CHECK(pmArenaBytes(256, kMaxCpus, kMaxCpus) == 256 + pmRoundUp(kMaxCpus * sizeof(PmIdleTable), 256) +
	                                                  kMaxCpus * 3 * 256);
	CHECK(sizeof(PmCpuHeader) == 16);
	CHECK(kPmGatePins25G241.pmKextRegister == &kPinPmKextRegister);
	CHECK(kPmGatePins25G241.initCompleteInitDoneMask == kPmInitCompleteInitDoneMask);
}
