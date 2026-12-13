// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// RyzentoshCPUHV's probe() gates (docs/LLMs/decisions/ADR-0004-hvf-svm-backend.md §4.2). Pure logic, host-testable,
// kernel-safe. The adapter reads CPUID and VM_CR on the CPU probe() runs on and fills HvCpuInfo; nothing here touches
// hardware. probe() returns NULL (AppleHV keeps the category, §3.1, T13) unless hvProbe() returns None.
//
// The gates, checked in this order; the first that fails is the reason:
//  1. vendor "AuthenticAMD" (CPUID 0), family 19h (CPUID 1 EAX; decodeCpuIdentity);
//  2. CPUID 8000_0000 EAX >= 8000_000A, so the SVM leaves exist (precondition of §4.2's leaves);
//  3. CPUID 8000_0001 ECX[2] SVM;
//  4. VM_CR (MSR C001_0114) was read, and SVMDIS (bit 4) is 0 (O8). LOCK (bit 3) only names the reason when SVMDIS
//     is 1: a BIOS that enabled SVM and locked VM_CR (SVMDIS 0, LOCK 1) passes;
//  5. CPUID 8000_000A EDX: NP (0), LbrVirt (1), NRIPS (3), VmcbClean (5), FlushByAsid (6), DecodeAssists (7),
//     V_SPEC_CTRL (20), VNMI (25), in that order;
//  6. CPUID 8000_000A EBX (NASID) >= 64.
// Not gates (§4.2, §4.13): VERW_CLEAR (8000_0021 EAX[5]), the microcode patch level, the hypervisor bit.
//
// Facts: AMD APM vol. 2 §15.4 (SVM enable, VM_CR bits 3 LOCK and 4 SVMDIS) and vol. 3, CPUID Fn8000_000A; the bench
// values are in ADR-0004 §4.2 (EAX 0x00a60f12, NASID 32768, EDX 0x1ebfbcff).

#pragma once

#include <stdint.h>

namespace RyzentoshCPUModel {

constexpr uint32_t kHvExtLeafSvm = 0x8000000Au;
constexpr uint32_t kHvExt1EcxSvm = 1u << 2;
constexpr uint64_t kHvVmCrLock = 1ull << 3;
constexpr uint64_t kHvVmCrSvmdis = 1ull << 4;
constexpr uint32_t kHvSvmNp = 1u << 0;
constexpr uint32_t kHvSvmLbrVirt = 1u << 1;
constexpr uint32_t kHvSvmNrips = 1u << 3;
constexpr uint32_t kHvSvmVmcbClean = 1u << 5;
constexpr uint32_t kHvSvmFlushByAsid = 1u << 6;
constexpr uint32_t kHvSvmDecodeAssists = 1u << 7;
constexpr uint32_t kHvSvmVSpecCtrl = 1u << 20;
constexpr uint32_t kHvSvmVnmi = 1u << 25;
constexpr uint32_t kHvMinAsids = 64;

// Raw values from the CPU probe() runs on.
struct HvCpuInfo {
	uint32_t leaf0Ebx, leaf0Ecx, leaf0Edx;  // CPUID 0: the vendor string (EBX, EDX, ECX)
	uint32_t leaf1Eax;                       // CPUID 1 EAX
	uint32_t extMaxLeaf;                     // CPUID 8000_0000 EAX
	uint32_t ext1Ecx;                        // CPUID 8000_0001 ECX
	uint32_t svmEbx;                         // CPUID 8000_000A EBX: the number of ASIDs
	uint32_t svmEdx;                         // CPUID 8000_000A EDX: the SVM features
	bool vmCrRead;                           // rdmsr_carefully(VM_CR) succeeded; the adapter reads it only with SVM
	uint64_t vmCr;                           // MSR C001_0114
};

// Why probe() declined. Closed; each value has one stable string.
enum class HvProbeReason : uint8_t {
	None,               // go
	NotAmd,             // "not-amd"
	Family,             // "family"
	ExtLeaves,          // "ext-leaves"
	NoSvm,              // "no-svm"
	VmCrUnreadable,     // "vm-cr-unreadable"
	SvmDisabledLocked,  // "svm-disabled-locked": SVMDIS 1, LOCK 1 (the BIOS turned SVM off)
	SvmDisabled,        // "svm-disabled": SVMDIS 1, LOCK 0
	NoNp,               // "no-np"
	NoLbrVirt,          // "no-lbrvirt"
	NoNrips,            // "no-nrips"
	NoVmcbClean,        // "no-vmcbclean"
	NoFlushByAsid,      // "no-flushbyasid"
	NoDecodeAssists,    // "no-decodeassists"
	NoVSpecCtrl,        // "no-v-spec-ctrl"
	NoVnmi,             // "no-vnmi"
	FewAsids,           // "few-asids"
	Count
};
constexpr uint32_t kHvProbeReasonCount = static_cast<uint32_t>(HvProbeReason::Count);
const char *hvProbeReasonString(HvProbeReason reason);

HvProbeReason hvProbe(const HvCpuInfo &cpu);

} // namespace RyzentoshCPUModel
