// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// The CPU join (docs/LLMs/decisions/ADR-0002-cstates-pmkextregister.md §5.2 steps 2-3) and the CPU-set gate (§5.3
// step 3). Pure logic, host-testable. Tables are keyed by xnu's CPU number (the provider's processor-number), never
// by IOCPUNumber.
//
// Facts:
//  - ADR-0002 §3.5 (AppleACPIPlatform, 25G241): each AppleACPICPU's provider carries processor-number (xnu's CPU
//    number, set from cpu_to_lapic), processor-id (the MADT processor UID) and processor-lapic (its APIC ID).
//  - ACPI 6.5 §5.2.12.2, §8.4: a processor device matches its MADT entry through _UID; Linux matches only an Integer
//    _UID.
//  - xnu x86_64 MAX_CPUS is 64. 256 processor devices is our own limit.

#pragma once

#include <stdint.h>

namespace RyzentoshCPUModel {

constexpr uint32_t kMaxCpus = 64;
constexpr uint32_t kMaxAcpiProcDevices = 256;
constexpr uint32_t kNoIndex = UINT32_MAX;

// One per AppleACPICPU provider.
struct CpuNub {
	bool propsOk;          // processor-number, processor-id and processor-lapic all read
	uint32_t number;       // processor-number
	uint32_t processorId;  // processor-id
	uint32_t lapic;        // processor-lapic
	bool hasOwnCst;        // the provider has a _CST
};

// One per ACPI0007 nub.
struct AcpiProcDevice {
	bool uidIsInteger;
	uint64_t uid;
	bool hasCst;
};

enum class CpuSetFailure : uint8_t {
	None,
	MissingProperties,   // a nub's properties couldn't be read
	OutOfRange,          // processor-number >= real_ncpus
	Duplicate,           // a second nub with the same processor-number
	Count,               // nub count != real_ncpus, real_ncpus not in 1..64, or no input
	ApicMismatch,        // processor-lapic != ml_get_apicid(processor-number)
};

struct CpuSetCheck {
	CpuSetFailure failure;
	uint32_t nub;   // the offending nub's index; kNoIndex for None and Count
};

// The numbers are exactly 0 .. realNcpus - 1, each once, and every lapic equals apicIdOf[number]. apicIdOf holds
// realNcpus entries (ml_get_apicid). On success nubOfCpu[n] is the nub of CPU n, kNoIndex from realNcpus on; on
// failure its contents are unspecified.
CpuSetCheck checkCpuSet(const CpuNub *nubs, uint32_t nubCount, uint32_t realNcpus, const uint32_t *apicIdOf,
                        uint32_t (&nubOfCpu)[kMaxCpus]);

enum class CstSource : uint8_t { Provider, Device, Halt };

enum class CstHaltReason : uint8_t {
	None,
	NoDevice,            // no device with an Integer _UID equal to processor-id
	Ambiguous,           // two or more
	DeviceHasNoCst,      // exactly one, without a _CST
	DeviceListInvalid,   // null with a non-zero count, or more than kMaxAcpiProcDevices
};

struct CstChoice {
	CstSource source;
	CstHaltReason reason;   // None unless source is Halt
	uint32_t device;        // the matched device for Device and DeviceHasNoCst, else kNoIndex
	uint32_t matches;       // devices whose _UID matched (not counted for Provider)
};

// Where a CPU's _CST comes from: the provider's own, else the single ACPI0007 device whose Integer _UID equals the
// provider's processor-id, else HLT with the reason.
CstChoice chooseCstSource(const CpuNub &nub, const AcpiProcDevice *devices, uint32_t deviceCount);

} // namespace RyzentoshCPUModel
