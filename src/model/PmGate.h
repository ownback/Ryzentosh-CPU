// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// B1's start and registration gate over an abstract platform (docs/LLMs/decisions/ADR-0002-cstates-pmkextregister.md
// §5.2, §5.3, §12; H5). Pure logic, host-testable, kernel-safe: no heap, no RTTI, no exceptions, no floating point,
// no static initializers. Every external call is a hook in PmPlatform; every buffer is the caller's.
//
// The sequence, strictly in the ADR's order:
//   start():  the single-instance claim; phase "waiting for platform"; the worker thread.
//   §5.2:     1 wait for the platform nub, then for the processor and ACPI0007 nubs to go quiet; 2 collect the CPUs
//             (n, p, a); 3 each CPU's _CST source; 4 parse; 5 read the FADT once (no CPU nub at all is refused as
//             cpu-set-count before it).
//   §5.3:     1 shapes of pmKextRegister and pmCPUControl, pmDispatch's address inside __DATA,__common; 2 pmDispatch
//             NULL, machdep.xcpm.mode 0; 3 the CPU set; 4 still active, pmKextRegister(102, NULL, &callbacks);
//             5 shapes of setPop, GetLCPU and initComplete, and initComplete's two targets (§12 item 2);
//             6 GetLCPU(n)->cpu_num == n; 7 ARAT; 8 MWAIT (then state 0 a C1 by HLT, §12 items 31, 36); 9 a deep state
//             left somewhere; 10 the per-CPU blocks, then publishBlocks (§12 item 32); 11 still active and
//             pmDispatch still NULL; 12 pmKextRegister(102, &table, &callbacks), initComplete.
// Any failure stops it: nothing is registered, exactly one fault line names the reason, the refusal is published.
//
// The C0 dry run (H5, §8 C0) is the template argument PmGateMode::DryRun, never a runtime switch: it runs through
// step 10 (step 4's callbacks-only call included), reports every check, and stops before step 11. Like the
// registering gate it stops at the first failure (a step-1 mismatch must never reach the callbacks-only call, which
// panics on another build's version check); the later checks report "not run". It also compares kern.uuid with the
// pinned UUID (§12 item 9), reported only. Steps 11-12 are
// only instantiated for PmGateMode::Register, so a dry-run build contains no call of the full pmKextRegister.
//
// Facts used here (the rest are in the headers included):
//  - pmKextRegister panics on a version other than 102, on NULL callbacks, and when pmDispatch is already set; with a
//    NULL table it only fills the callbacks (§3.1; docs/LLMs/re/B1-pm-interfaces.md §2).
//  - CPUID Fn0000_0005 EBX[15:0] = the largest monitor-line size in bytes (Intel SDM vol. 2, CPUID; AMD APM vol. 3).
//  - The bench (§3.5-§3.7): 24 CPUs, monitor line 64 bytes.

#pragma once

#include <stddef.h>
#include <stdint.h>

#include "AcpiObject.h"
#include "CStateTable.h"
#include "CpuJoin.h"
#include "Fadt.h"
#include "HotPath.h"
#include "IdleSelect.h"
#include "KernelPins25G241.h"
#include "KernelShape.h"
#include "PmLatency.h"
#include "PmLayout.h"

namespace RyzentoshCPUModel {

// ---- Results ------------------------------------------------------------------------------------------------------

// Why nothing was registered. Closed; each value has one stable string (pmGateReasonString), published as
// CStatesReason.
enum class PmGateReason : uint8_t {
	None,
	ThreadStart,              // start(): the worker thread couldn't be started
	WorkerMemory,             // the worker couldn't allocate its workspace (the adapter's, before §5.2 step 1)
	PlatformWait,             // §5.2 step 1: waitForMatchingService returned NULL
	FadtUnreadable,           // §5.2 step 5
	FadtCstCnt,               // §5.2 step 5: CST_CNT != 0
	ShapePmKextRegister,      // §5.3 step 1
	ShapePmCPUControl,        // §5.3 step 1 (also: its pin has no RIP-relative mask at the pinned index)
	CommonSection,            // §5.3 step 1: __DATA,__common not found, or its slide fails
	DispatchOutsideCommon,    // §5.3 step 1
	DispatchSet,              // §5.3 step 2: pmDispatch is not NULL
	XcpmModeUnreadable,       // §5.3 step 2: sysctlbyname failed
	XcpmModeNonZero,          // §5.3 step 2
	CpuSetProperties,         // §5.3 step 3 (CpuSetFailure::MissingProperties)
	CpuSetCount,              // §5.3 step 3 (a gap: fewer or more nubs than real_ncpus)
	CpuSetOutOfRange,         // §5.3 step 3
	CpuSetDuplicate,          // §5.3 step 3
	CpuSetApic,               // §5.3 step 3
	InactiveBeforeCallbacks,  // §5.3 step 4
	ShapeSetPop,              // §5.3 step 5
	ShapeGetLcpu,             // §5.3 step 5
	ShapeInitComplete,        // §5.3 step 5 (also: its pin lacks the two target masks)
	InitCompleteDispatch,     // §12 item 2: its first RIP target isn't pmCPUControl's pmDispatch
	InitDoneOutsideCommon,    // §12 item 2: its last store isn't a 4-aligned __common address
	LcpuNull,                 // §5.3 step 6
	LcpuCpuNum,               // §5.3 step 6
	NoDeepState,              // §5.3 step 9
	BlockBuffer,              // §5.3 step 10: the injected buffer can't hold the layout
	InactiveBeforeRegister,   // §5.3 step 11
	DispatchSetLate,          // §5.3 step 11
	Count
};
constexpr uint32_t kPmGateReasonCount = static_cast<uint32_t>(PmGateReason::Count);
const char *pmGateReasonString(PmGateReason reason);

// CStatesPhase.
enum class PmGatePhase : uint8_t { WaitingForPlatform, Collecting, Checking, Registered, Refused, DryRunComplete, Count };
constexpr uint32_t kPmGatePhaseCount = static_cast<uint32_t>(PmGatePhase::Count);
const char *pmGatePhaseString(PmGatePhase phase);

// Every pass/fail check, in the order it runs; the dry run reports each one.
enum class PmGateCheck : uint8_t {
	Platform,             // §5.2 step 1
	Fadt,                 // §5.2 step 5
	ShapePmKextRegister,  // §5.3 step 1
	ShapePmCPUControl,
	DispatchAddress,      // __common found, pmDispatch inside it
	DispatchNull,         // step 2
	XcpmMode,
	CpuSet,               // step 3
	ServiceActive,        // step 4
	ShapeSetPop,          // step 5
	ShapeGetLcpu,
	ShapeInitComplete,
	InitCompleteTargets,
	Lcpu,                 // step 6
	DeepState,            // step 9 (steps 7-8 are drops, reported in PmGateReport.caps)
	Blocks,               // step 10
	ServiceActiveLate,    // step 11
	DispatchNullLate,
	KernelUuid,           // dry run only (§12 item 9): reported, never a refusal
	Count
};
constexpr uint32_t kPmGateCheckCount = static_cast<uint32_t>(PmGateCheck::Count);
// The index of a fault line that no check produced (thread-start, worker-memory): the line names no check.
constexpr uint32_t kPmNoCheck = kPmGateCheckCount;
enum class PmCheckResult : uint8_t { NotRun, Passed, Failed };

// A stable name per check and per result, for the C0 report in ioreg.
const char *pmGateCheckString(PmGateCheck check);
const char *pmCheckResultString(PmCheckResult result);

// ---- The platform ------------------------------------------------------------------------------------------------

struct PmCpuidRegs {
	uint32_t eax, ebx, ecx, edx;
};

enum class PmGateLogKind : uint8_t {
	Fault,      // the one refusal line: reason; index = the failed PmGateCheck, or kPmNoCheck before any check
	Declined,   // start(): another instance holds the claim
	CpuNub,     // §5.2 step 2, per nub: index = nub, a = processor-number, b = processor-id, c = processor-lapic
	Cst,        // §5.2 steps 3-4, per nub: index = nub, a = CstSource, b = CstHaltReason | device << 8, c = states
	            // kept | CstStatus << 8 | evaluated << 16 (bit 16: _CST evaluated, bit 17: evaluation failed)
	Fadt,       // §5.2 step 5: a = PM1a status port | PM1b status port << 16, b = CST_CNT | Type3Drop << 8,
	            // c = PM1a control port
	Caps,       // §5.3 steps 7-8: a = ARAT | MONITOR << 1 | EMX << 2 | IBE << 3, b = CPUID 5 EDX, c = monitor line
	Tables,     // §5.3 step 10: a = unique tables, b = CPUs without a table (the kernel's hlt), c = arena bytes used
	Registered, // §5.3 step 12
	DryRun,     // the dry run stopped before step 11
	KernelUuid, // dry run: a = 1 if kern.uuid equals the pinned UUID
	Pm1,        // §5.2 step 5, §5.7, read-only: a = PM1a status, b = PM1b status, c = PM1a control (BM_RLD = bit 1);
	            // each value | 1 << 16 when its port was read (a port of 0 isn't read)
};

struct PmBlocks;   // §5.3 step 10, below

struct PmGateLogLine {
	PmGateLogKind kind;
	PmGateReason reason;
	uint32_t index;
	uint64_t a, b, c;
};

// One function per external call. ctx is passed back unchanged. Every hook is required, except registerDispatch
// (never called by a dry run) and kernelUuid (only called by a dry run). publishBlocks is required in both modes.
struct PmPlatform {
	void *ctx;
	// start(): retain the service, kernel_thread_start, thread_deallocate. On failure the hook releases the retain.
	bool (*startThread)(void *ctx);
	// §5.2 step 1: waitForMatchingService(serviceMatching("IOPlatformExpertDevice")), no timeout, reference released;
	// false when it returned NULL. Then waitQuiet(), no timeout, on every processor and every ACPI0007 nub.
	bool (*waitForPlatform)(void *ctx);
	void (*waitQuietNubs)(void *ctx);
	// §5.2 step 2: one CpuNub per AppleACPICPU provider (n, p, a, and whether it has a _CST). Writes at most max and
	// returns how many there are, which may exceed max.
	uint32_t (*collectCpuNubs)(void *ctx, CpuNub *out, uint32_t max);
	// §5.2 step 3: one AcpiProcDevice per "ACPI0007" nub (_UID by evaluateInteger). Same contract.
	uint32_t (*collectAcpiDevices)(void *ctx, AcpiProcDevice *out, uint32_t max);
	// §5.2 step 4: evaluate _CST on the provider of nub `index` (CstSource::Provider) or on ACPI0007 device `index`
	// (CstSource::Device). NULL if the evaluation failed. The view is valid until the next evaluateCst call.
	const AcpiObject *(*evaluateCst)(void *ctx, CstSource source, uint32_t index);
	// §5.2 step 5: getACPITableData("FACP", 0) on CPU 0's provider (the adapter chooses it): the whole table. False
	// if it can't be read. The bytes stay valid for the rest of the gate.
	bool (*readFadtTable)(void *ctx, const uint8_t **table, uint32_t *length);
	// §5.2 step 5, §5.5 BM_RLD, §5.7: a 16-bit read (inw) of an I/O port, to log the PM1 status registers and PM1a
	// control's BM_RLD once. Read-only: the gate never writes a port (§5.5, "BM_RLD: not written").
	uint16_t (*readPort16)(void *ctx, uint16_t port);
	// §5.3 step 1: the exported functions' addresses, and a view of `length` bytes of kernel code at `address` (NULL
	// if it can't be read). Also used in step 5 for the callback targets.
	uint64_t (*pmKextRegisterAddress)(void *ctx);
	uint64_t (*pmCPUControlAddress)(void *ctx);
	const uint8_t *(*codeBytes)(void *ctx, uint64_t address, uint32_t length);
	// §5.3 step 1: from _mh_execute_header: its address, its __TEXT vmaddr (getsegbynamefromheader), and the
	// __DATA,__common address and size (getsectdatafromheader). False if either isn't found.
	bool (*commonSection)(void *ctx, uint64_t *headerAddr, uint64_t *textVmaddr, uint64_t *sectAddr,
	                      uint64_t *sectSize);
	// §5.3 steps 2 and 11: an 8-byte, 8-aligned load at an address already checked to be inside __common.
	uint64_t (*readKernelPointer)(void *ctx, uint64_t address);
	// §5.3 step 2: sysctlbyname("machdep.xcpm.mode"); false on an error.
	bool (*xcpmMode)(void *ctx, int64_t *mode);
	// §5.3 step 3: real_ncpus and ml_get_apicid(cpu).
	uint32_t (*realNcpus)(void *ctx);
	uint32_t (*apicId)(void *ctx, uint32_t cpu);
	// §5.3 steps 4 and 11: the service's isInactive().
	bool (*isInactive)(void *ctx);
	// §5.3 step 4: pmKextRegister(version, NULL, callbacks).
	void (*registerCallbacksOnly)(void *ctx, uint32_t version, PmCallbacks *callbacks);
	// §5.3 step 10 done (ADR-0002 §12 item 32): make the built blocks the ones MachineIdle, the setters, ioreg and the
	// sysctls read. Called once, as soon as the blocks are built and before step 11, in both modes: before
	// registerDispatch makes the setters reachable, and so that a later refusal still shows the tables. Never
	// called when the blocks weren't built.
	void (*publishBlocks)(void *ctx, const PmBlocks *blocks);
	// §5.3 step 12: pmKextRegister(version, table, callbacks). Register mode only.
	void (*registerDispatch)(void *ctx, uint32_t version, const PmDispatchTable *table, PmCallbacks *callbacks);
	// §5.3 step 6: callbacks->GetLCPU(cpu) as an address (0 = NULL), and that x86_lcpu's cpu_num (lcpuCpuNum).
	uintptr_t (*getLcpu)(void *ctx, const PmCallbacks *callbacks, uint32_t cpu);
	uint32_t (*lcpuCpuNum)(void *ctx, uintptr_t lcpu);
	// §5.3 steps 7-8, 10: CPUID leaves 1, 5 and 6 (subleaf 0).
	PmCpuidRegs (*cpuid)(void *ctx, uint32_t leaf);
	// §5.3 step 12: callbacks->initComplete().
	void (*initComplete)(void *ctx, const PmCallbacks *callbacks);
	// §5.7: CStatesPhase; CStatesRegistered = true; CStatesRegistered = false with CStatesReason.
	void (*publishPhase)(void *ctx, PmGatePhase phase);
	void (*publishRegistered)(void *ctx);
	void (*publishRefusal)(void *ctx, PmGateReason reason);
	// One os_log line; PmGateLogKind::Fault lines are faults.
	void (*log)(void *ctx, const PmGateLogLine *line);
	// Dry run only (§12 item 9): kern.uuid, not NUL-terminated; false on an error.
	bool (*kernelUuid)(void *ctx, const char **uuid, uint32_t *length);
};

// The five pins and the three decoded masks (KernelPins25G241.h). Injected, so tests use synthetic functions and the
// C7 builds a deliberately wrong pin.
struct PmGatePins {
	const ShapePin *pmKextRegister;
	const ShapePin *pmCPUControl;
	const ShapePin *setPop;
	const ShapePin *getLcpu;
	const ShapePin *initComplete;
	uint32_t controlDispatchMask;        // pmCPUControl -> _pmDispatch
	uint32_t initCompleteDispatchMask;   // initComplete -> _pmDispatch
	uint32_t initCompleteInitDoneMask;   // initComplete -> _pmInitDone
};

inline constexpr PmGatePins kPmGatePins25G241 = {
	&kPinPmKextRegister, &kPinPmCPUControl, &kPinSetPop, &kPinPmGetLogicalCPU, &kPinPmInitComplete,
	kPmCPUControlDispatchMask, kPmInitCompleteDispatchMask, kPmInitCompleteInitDoneMask,
};

// ---- The per-CPU blocks (§5.3 step 10) ---------------------------------------------------------------------------

// One shared, read-only table. CPUs whose parsed tables are equal share one.
struct PmIdleTable {
	uint32_t count;               // 1..kMaxCStates
	uint16_t bmStatusPortA;       // PM1a status port for BM_STS, 0 if type 3 was dropped
	uint16_t bmStatusPortB;       // PM1b status port, 0 = none
	CState states[kMaxCStates];   // entry method and address, latency-sorted
	IdleState idle[kMaxCStates];  // exit latency and target residency, ns
};

// The second line of a CPU's block.
struct PmCpuHeader {
	const PmIdleTable *table;   // NULL: the kernel's sti; hlt; cli
	uintptr_t lcpu;             // GetLCPU(n) from step 6
};

// The third and following lines; written only by its own CPU, read with relaxed loads (§5.7).
struct PmCpuCounters {
	uint64_t usage[kMaxCStates];
	uint64_t timeNs[kMaxCStates];
	uint64_t stepDowns[kMaxCStates];   // PredictorStepDowns: entries on which step 5 stepped over that state
	uint64_t budgetCapped;             // entries whose candidate the budget kept shallower (kCapBudget)
	uint64_t limitCapped;              // entries whose candidate the latency limit kept shallower (kCapLimit)
	uint64_t bmDemotions;              // type-3 picks re-chosen because BM_STS was set (step 6)
	Predictor predictor;
};

constexpr uint32_t kPmMinLineBytes = 64;

// CPUID 5 EBX[15:0], at least 64, rounded up to a power of two (at most 65536).
constexpr uint32_t monitorLineBytes(uint32_t leaf5Ebx) {
	uint32_t want = leaf5Ebx & 0xFFFFu;
	uint32_t line = kPmMinLineBytes;
	while (line < want)
		line <<= 1;
	return line;
}

constexpr uint64_t pmRoundUp(uint64_t v, uint64_t line) { return (v + line - 1) / line * line; }

// A block: [MONITOR line][header line][counter lines].
constexpr uint64_t pmBlockStride(uint32_t line) {
	return 2 * static_cast<uint64_t>(line) + pmRoundUp(sizeof(PmCpuCounters), line);
}

// The bytes from the line-aligned base: [limits line][tables, rounded to a line][cpus blocks]. The caller's buffer
// also needs up to line - 1 bytes in front to align the base.
constexpr uint64_t pmArenaBytes(uint32_t line, uint32_t cpus, uint32_t tables) {
	return line + pmRoundUp(static_cast<uint64_t>(tables) * sizeof(PmIdleTable), line) +
	       static_cast<uint64_t>(cpus) * pmBlockStride(line);
}

// Where MachineIdle and the setters find their data; filled at step 10 and handed to publishBlocks, before step 12
// makes the setters reachable.
struct PmBlocks {
	PmLatencyLimits *limits;   // the first line of its own, written only by the setters
	PmIdleTable *tables;
	uint32_t tableCount;
	uint8_t *firstBlock;
	uint64_t blockStride;
	uint32_t lineBytes;
	uint32_t cpuCount;
	uint64_t bytesUsed;        // from the aligned base
};

// The injected, wired, never-freed buffer (the caller allocates it; the model never does).
struct PmArena {
	uint8_t *bytes;
	uint64_t size;
	PmBlocks blocks;
};

RCPU_HOT_INLINE uint8_t *pmCpuBlock(const PmBlocks &b, uint32_t cpu) {
	return b.firstBlock + static_cast<uint64_t>(cpu) * b.blockStride;
}
RCPU_HOT_INLINE uint8_t *pmMonitorLine(const PmBlocks &b, uint32_t cpu) { return pmCpuBlock(b, cpu); }
RCPU_HOT_INLINE PmCpuHeader *pmCpuHeader(const PmBlocks &b, uint32_t cpu) {
	return reinterpret_cast<PmCpuHeader *>(pmCpuBlock(b, cpu) + b.lineBytes);
}
RCPU_HOT_INLINE PmCpuCounters *pmCpuCounters(const PmBlocks &b, uint32_t cpu) {
	return reinterpret_cast<PmCpuCounters *>(pmCpuBlock(b, cpu) + 2 * static_cast<uint64_t>(b.lineBytes));
}

// ---- The gate ----------------------------------------------------------------------------------------------------

// The PM1 registers as read once after the FADT (§5.2 step 5, §5.7). Logged and published; nothing depends on them.
struct PmPm1Registers {
	bool statusARead, statusBRead, controlRead;   // false when the FADT gave no such port
	uint16_t statusA, statusB, control;
};
constexpr uint16_t kPm1StatusBmSts = 1u << 4;    // PM1 status bit 4, write-1-to-clear (ACPI 6.5 §4.8.3.1)
constexpr uint16_t kPm1ControlBmRld = 1u << 1;   // PM1 control bit 1 (ACPI 6.5 §4.8.3.2)

struct PmGateReport {
	PmGateReason reason;
	PmCheckResult checks[kPmGateCheckCount];
	uint32_t cpus;                 // real_ncpus
	uint32_t nubs;                 // CPU nubs found
	uint32_t devices;              // ACPI0007 nubs found
	uint32_t cpusWithDeepState;    // after every drop
	uint32_t uniqueTables;
	uint32_t cpusWithoutTable;
	CpuIdleCaps caps;
	uint32_t lineBytes;
	PmPm1Registers pm1;
	bool registered;
};

// Everything the gate reads and works on: about 25 KB, so the caller provides it (a kernel thread's stack is 16 KB).
// It may be freed once the gate returns: nothing registered points into it.
struct PmGateWork {
	CpuNub nubs[kMaxCpus];
	uint32_t nubCount;                    // as reported; may exceed kMaxCpus
	AcpiProcDevice devices[kMaxAcpiProcDevices];
	uint32_t deviceCount;                 // as reported; may exceed kMaxAcpiProcDevices
	CstChoice choices[kMaxCpus];          // by nub
	CStateTable tables[kMaxCpus];         // by nub; count 0 = the kernel's hlt
	CstReport cstReports[kMaxCpus];       // by nub
	DropReport drops[kMaxCpus];           // by nub
	FadtInfo fadt;
	KernelRange common;
	uint64_t dispatchAddr;
	uint64_t initDoneAddr;
	uint32_t realNcpus;
	uint32_t apicIdOf[kMaxCpus];
	uint32_t nubOfCpu[kMaxCpus];
	CpuSetCheck cpuSet;
	PmCallbacks callbacks;
	uintptr_t lcpu[kMaxCpus];             // by CPU
	uint32_t tableOfCpu[kMaxCpus];        // by CPU: index into the unique tables, kNoIndex = none
	uint32_t uniqueNub[kMaxCpus];         // the nub whose table each unique table copies
	PmGateReport report;
};

enum class PmGateMode : uint8_t { Register, DryRun };

// The single-instance claim (§5.3 "After step 12"): a compare-and-swap from 0 to 1, never released.
constexpr uint32_t kPmClaimFree = 0;
constexpr uint32_t kPmClaimOwned = 1;
inline bool claimPmInstance(uint32_t &claim) {
	uint32_t expected = kPmClaimFree;
	return __atomic_compare_exchange_n(&claim, &expected, kPmClaimOwned, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
}

enum class PmStart : uint8_t {
	Started,    // the worker runs runPmGate; start() returns true
	Declined,   // another instance holds the claim; start() returns false
	Refused,    // ThreadStart was published; start() still returns true, so the reason stays visible
};

// start(): the claim, the phase "waiting for platform", then the thread.
PmStart startPmGate(const PmPlatform &p, uint32_t &claim);

// Exact, all 36 characters, against kPinnedKernelUuid (§12 item 9).
bool kernelUuidMatchesPin(const char *uuid, uint32_t length);

// Drops every state of one ACPI type in place, keeping the order; returns how many (the FADT's type-3 drop).
uint32_t dropStatesOfType(CStateTable &table, uint8_t acpiType);

// Field by field (CState has padding).
bool sameCStateTable(const CStateTable &a, const CStateTable &b);

// Step 10 on its own: dedupes w.tables over w.nubOfCpu, lays out arena and fills arena.blocks. None or BlockBuffer.
// Writes the limits line (none), the tables, the header lines and the counters; never the MONITOR lines.
PmGateReason buildPmBlocks(PmGateWork &w, uint32_t lineBytes, uint16_t bmPortA, uint16_t bmPortB, PmArena &arena);

// §5.2 steps 1-6 and §5.3 steps 1-10, shared by both modes. On failure it has already refused (one fault line, the
// phase, the refusal) and returns the reason.
PmGateReason runPmGateThroughBlocks(const PmPlatform &p, const PmGatePins &pins, PmGateWork &w, PmArena &arena);

// The refusal: report, one fault line, phase Refused, CStatesReason. Exposed for the template below.
PmGateReason refusePmGate(const PmPlatform &p, PmGateWork &w, PmGateCheck check, PmGateReason reason);

// The worker. Returns None when it registered (Register) or passed every check (DryRun).
template <PmGateMode kMode>
PmGateReason runPmGate(const PmPlatform &p, const PmGatePins &pins, const PmDispatchTable &table, PmGateWork &w,
                       PmArena &arena) {
	PmGateReason r = runPmGateThroughBlocks(p, pins, w, arena);
	// Step 10 built the blocks (None means it did): publish them now, at the same point in both modes, before step
	// 11 and before step 12 makes the setters reachable (§12 item 32).
	if (r == PmGateReason::None)
		p.publishBlocks(p.ctx, &arena.blocks);
	if constexpr (kMode == PmGateMode::DryRun) {
		// kern.uuid is compared after the checks, whatever their result, so a failing dry run says which kernel it
		// met. It never changes the result.
		(void)table;
		PmCheckResult uuid = PmCheckResult::NotRun;
		const char *s = nullptr;
		uint32_t n = 0;
		if (p.kernelUuid != nullptr && p.kernelUuid(p.ctx, &s, &n))
			uuid = kernelUuidMatchesPin(s, n) ? PmCheckResult::Passed : PmCheckResult::Failed;
		w.report.checks[static_cast<uint32_t>(PmGateCheck::KernelUuid)] = uuid;
		PmGateLogLine uuidLine = {PmGateLogKind::KernelUuid, PmGateReason::None, 0,
		                          uuid == PmCheckResult::Passed ? 1u : 0u, 0, 0};
		p.log(p.ctx, &uuidLine);
		if (r != PmGateReason::None)
			return r;
		PmGateLogLine done = {PmGateLogKind::DryRun, PmGateReason::None, 0, 0, 0, 0};
		p.log(p.ctx, &done);
		p.publishPhase(p.ctx, PmGatePhase::DryRunComplete);
		return PmGateReason::None;
	} else {
		if (r != PmGateReason::None)
			return r;
		// Step 11.
		if (p.isInactive(p.ctx))
			return refusePmGate(p, w, PmGateCheck::ServiceActiveLate, PmGateReason::InactiveBeforeRegister);
		w.report.checks[static_cast<uint32_t>(PmGateCheck::ServiceActiveLate)] = PmCheckResult::Passed;
		if (p.readKernelPointer(p.ctx, w.dispatchAddr) != 0)
			return refusePmGate(p, w, PmGateCheck::DispatchNullLate, PmGateReason::DispatchSetLate);
		w.report.checks[static_cast<uint32_t>(PmGateCheck::DispatchNullLate)] = PmCheckResult::Passed;
		// Step 12. The setters are reachable from here on; step 10 initialised their line and publishBlocks
		// published it.
		p.registerDispatch(p.ctx, kPmDispatchVersion, &table, &w.callbacks);
		p.initComplete(p.ctx, &w.callbacks);
		w.report.registered = true;
		PmGateLogLine line = {PmGateLogKind::Registered, PmGateReason::None, 0, w.report.uniqueTables,
		                      w.report.cpusWithDeepState, 0};
		p.log(p.ctx, &line);
		p.publishPhase(p.ctx, PmGatePhase::Registered);
		p.publishRegistered(p.ctx);
		return PmGateReason::None;
	}
}

} // namespace RyzentoshCPUModel
