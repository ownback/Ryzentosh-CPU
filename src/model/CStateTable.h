// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// A processor's _CST, parsed into the idle states B1 may enter, and the drops that depend on the CPU
// (docs/LLMs/decisions/ADR-0002-cstates-pmkextregister.md §5.2 step 4, §5.3 steps 7-9). Pure logic, host-testable.
//
// Facts:
//  - _CST layout (ACPI 6.5 §8.4.2.1): Package { Count, CState[Count] }, each CState a Package { Register (Buffer),
//    Type (Integer 1..3), Latency (Integer, µs), Power (Integer, mW) }.
//  - Register is one Generic Register descriptor (ACPI 6.5 §6.4.3.7): byte 0 = 0x82, bytes 1-2 = length (LE, 0x0C),
//    then address space, bit width, bit offset, access size, 64-bit address. A resource template adds an End Tag.
//  - Space 0x7F = Functional Fixed Hardware. The x86 FFH C-state encoding (Intel's processor vendor-specific ACPI
//    interface; Linux applies it to AMD too, acpi_processor_ffh_cstate_probe, studied only) puts a vendor code in bit
//    width and a class in bit offset; class 2 = native C-state beyond HALT, with the MWAIT hint in Address.
//    Space 0x01 = SystemIO: entering the state is a byte read of the port (ADR-0002 §4.2).
//  - MWAIT hint (Intel SDM vol. 2, MWAIT): EAX bits 7:4 = target C-state minus one, with 0xF
//    meaning C0; bits 3:0 = sub-state. CPUID Fn0000_0005 EDX: nibble n = sub-states supported for C-state n
//    (nibble 0 = C0). ECX bit 0 = EMX (MWAIT extensions enumerated), bit 1 = IBE (interrupts break MWAIT with IF=0).
//    CPUID Fn0000_0001 ECX bit 3 = MONITOR/MWAIT. CPUID Fn0000_0006 EAX bit 2 = ARAT (APIC timer always running).
//  - The bench (BIOS 4005, ADR-0002 §3.6-3.7): C1 FFH class 2 hint 0, C2 port 0x414 (18 µs), C3 port 0x415 (350 µs);
//    ARAT, MONITOR, EMX and IBE set; leaf 5 EDX 0x11.

#pragma once

#include <stdint.h>

#include "AcpiObject.h"

namespace RyzentoshCPUModel {

enum class CStateMethod : uint8_t { Halt, Mwait, Port };

struct CState {
	uint8_t acpiType;       // 1..3
	CStateMethod method;
	uint64_t address;       // Mwait: the hint; Port: the I/O port; Halt: 0
	uint32_t latencyUs;
	uint32_t powerMw;
};

constexpr uint32_t kMaxCStates = 8;

struct CStateTable {
	CState states[kMaxCStates];   // sorted by latency, ascending
	uint32_t count;
};

// Why the whole _CST was refused.
enum class CstStatus : uint8_t {
	Ok,
	NotPackage,      // not a Package, or no elements at all
	BadCount,        // element 0 isn't an Integer, or it is 0
	CountMismatch,   // Count != elements - 1
};

// The verdict on one entry.
enum class CstVerdict : uint8_t {
	Kept,
	BadShape,             // not a Package of Buffer, Integer, Integer, Integer; or latency/power beyond 32 bits
	BadRegister,          // not a Generic Register descriptor of at least 15 bytes
	BadType,              // type outside 1..3
	UnknownSpace,         // neither FFH nor SystemIO
	UnsupportedFfhClass,  // FFH, not class 2, and deeper than C1
	BadPort,              // SystemIO port 0 or beyond 0xFFFF
	Duplicate,            // same type, method and address as an earlier kept entry
	TooMany,              // kMaxCStates already kept
};
constexpr uint32_t kCstVerdictCount = static_cast<uint32_t>(CstVerdict::TooMany) + 1;
constexpr uint32_t kCstReportEntries = 16;

struct CstReport {
	CstStatus status;
	uint64_t declaredCount;                    // element 0, when it is an Integer
	uint32_t entriesSeen;                      // entries examined (0 when the package was refused)
	uint32_t kept;
	CstVerdict verdicts[kCstReportEntries];    // the first kCstReportEntries entries, in input order
	uint32_t verdictCount[kCstVerdictCount];   // every entry, by verdict
};

// Parses `cst`. Returns false, with out.count = 0, when the package as a whole is invalid (report.status says why).
// Otherwise returns true; out holds the kept states (possibly none), sorted by latency (stable).
bool parseCst(const AcpiObject &cst, CStateTable &out, CstReport &report);

struct CpuIdleCaps {
	bool arat;           // CPUID 6 EAX[2]
	bool monitor;        // CPUID 1 ECX[3]
	bool mwaitEmx;       // CPUID 5 ECX[0]
	bool mwaitIbe;       // CPUID 5 ECX[1]
	uint32_t leaf5Edx;   // CPUID 5 EDX
};

// Whether MWAIT can enter `hint`: MONITOR, EMX and IBE, and a non-zero sub-state count in leaf 5 EDX for the hint's
// C-state. A hint beyond 32 bits doesn't fit EAX and isn't usable.
constexpr bool mwaitHintUsable(const CpuIdleCaps &caps, uint64_t hint) {
	if (!caps.monitor || !caps.mwaitEmx || !caps.mwaitIbe || hint > 0xFFFFFFFFu)
		return false;
	uint32_t nibble = static_cast<uint32_t>(((hint >> 4) & 0xF) + 1) & 0xF;   // 0xF + 1 wraps to C0's nibble
	return ((caps.leaf5Edx >> (nibble * 4)) & 0xF) != 0;
}

struct DropReport {
	uint32_t noArat;         // type 2/3 states dropped for lack of ARAT
	uint32_t mwaitToHalt;    // type-1 MWAIT states turned into HALT
	uint32_t mwaitDropped;   // type 2/3 MWAIT states dropped
	uint32_t duplicates;     // HALT C1s dropped because the fallback, or ensureHaltC1, made them equal to an earlier one
	uint32_t haltC1Inserted; // ensureHaltC1 put a HALT C1 at index 0
	uint32_t droppedForC1;   // ensureHaltC1 dropped the deepest state of a full table to make room
	uint32_t c1MwaitToHalt;  // ensureHaltC1 made a usable MWAIT state 0 enter by HLT (revision 5, §12 item 36)
};

// ADR-0002 §5.3 steps 7-8, in place; the order (by latency) is kept. Resets report.
void applyCpuIdleCaps(CStateTable &table, const CpuIdleCaps &caps, DropReport &report);

// ADR-0002 §5.5 "C1 is always allowed", §12 items 31 and 36: after every drop, state 0 of a non-empty table is a C1
// that isn't entered by MWAIT, so that MachineIdle's always-allowed state 0 is a C1, the BM_STS re-choice can't end on
// a type-3 state, and state 0 is never MWAIT hint 0 (shallower than the kernel's HLT on the bench, item 36).
//  - Where state 0 is a type-1 MWAIT state, it is entered by HLT instead (method Halt, address 0); its latency and
//    power stay as parsed, so every choice is unchanged. A later HALT C1 is then its duplicate and goes. A type-1
//    SystemIO state 0 stays as it is, and so do deeper MWAIT states.
//  - Where state 0 isn't type 1, a HALT C1 (latency 0, power 0: the kernel's own sti; hlt; cli) is inserted at index
//    0. A later HALT C1 is then its duplicate and goes; otherwise a full table loses its deepest state.
// An empty table stays empty (the CPU keeps the kernel's hlt, §12 item 12). Adds to report, never resets it; the order
// (by latency) is kept.
void ensureHaltC1(CStateTable &table, DropReport &report);

// Gate 9: a state deeper than C1 (ACPI type 2 or 3) is left.
constexpr bool hasDeepState(const CStateTable &table) {
	for (uint32_t i = 0; i < table.count && i < kMaxCStates; i++)
		if (table.states[i].acpiType >= 2)
			return true;
	return false;
}

} // namespace RyzentoshCPUModel
