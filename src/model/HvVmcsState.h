// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Illia Haidai (amdhv, from RyzenHV); modifications (c) 2026 Ryzentosh-CPU contributors
//
// The guest state between the kernel's VMCS slots and the VMCB, the event injection, the exit-information writeback
// and the register file (ADR-0004 §4.8, §4.9; M2b item 2d; A0 Q5/Q6). Pure logic, host-testable, kernel-safe.
// Derived from amdhv vmcs/VmcsState.hpp and memory/VmxMap.hpp @ 627b9f1 (mapField, attribFromAr/arFromAttrib,
// intelCpl, eventInjFromVmx, the CR4.VMXE/CR0.NW/EFER.SVME shadows; PROVENANCE.md).
//
// The kernel keeps one u64 per VMCS slot (HvVcpuIf.h's table): the VMX view, exactly as the client wrote it or as the
// last exit left it. The VMCB save area is rebuilt from it before every VMRUN (hvVmcbFromSlots) and read back into it
// after every #VMEXIT (hvSlotsFromVmcb). Bits SVM can't hold keep their VMX value in the slot:
//  - CR4.VMXE: Intel clients set it (QEMU's HVF backend always does, hidden by the CR4 mask); VMRUN refuses it.
//  - CR0.NW without CD: VMX accepts it, VMRUN refuses it (VMEXIT_INVALID); the VMCB gets CR0 without NW.
//  - EFER.SVME: always 1 in the VMCB (architectural), never seen in the slot. EFER.LMA follows the "IA-32e mode guest"
//    entry control (bit 9), as VM entry does.
//  - The CPL: SVM keeps it separately; VMX takes it from SS.DPL (0 in real mode, 3 in virtual-8086 mode).
//  - A segment marked unusable (access rights bit 16) gets VMCB attributes 0 (not present).
//  - The interruptibility state: bits 0/1 (STI / MOV-SS blocking) are the VMCB interrupt shadow; the others stay in
//    the slot.
// Design, not RE: the activity state must be 0 (active) at entry, since MISC doesn't advertise the HLT, shutdown or
// wait-for-SIPI states (HvVcpuIf.h); any other value is a VM-entry failure (exit 0x80000021), as on a CPU without them.
// The register file (rw+0xc80, by hv_x86_reg_t): the framework keeps RAX, RCX, RDX, RBX, RSI, RDI, RBP, R8-R15, CR1,
// CR2, DR0-DR6, TPR and XCR0 there (read_register's mask 0x6fe600003fefc, A0 Q6); RIP, RFLAGS, RSP, the segments, CR0,
// CR3, CR4 and DR7 go through the slot cache.

#pragma once

#include <stdint.h>

#include "HvExit.h"
#include "HvVcpuIf.h"
#include "HvVmcb.h"

namespace RyzentoshCPUModel {

// Named slots (HvVcpuIf.cpp's table; test_hvvmcs checks each against hvSlotField).
namespace hvslot {
constexpr uint32_t kPin = 1, kProc = 2, kProc2 = 3, kEntry = 4, kExit = 5, kDebugctl = 6, kEfer = 7, kActivity = 8;
constexpr uint32_t kCr0Mask = 10, kCr0 = 11, kCr4Mask = 12, kCr4 = 13, kExceptionBitmap = 14;
constexpr uint32_t kSelector = 15;   // ES, CS, SS, DS, FS, GS, LDTR, TR: 15..22
constexpr uint32_t kEntryIntrInfo = 30, kEntryExcError = 31, kEntryInstrLen = 32, kTprThreshold = 33;
constexpr uint32_t kLimit = 36;      // 36..43
constexpr uint32_t kGdtrLimit = 44, kIdtrLimit = 45;
constexpr uint32_t kAccessRights = 46;   // 46..53
constexpr uint32_t kInterruptibility = 54, kSysenterCs = 55, kTimerValue = 56, kCr0Shadow = 57, kCr4Shadow = 58;
constexpr uint32_t kCr3 = 63;
constexpr uint32_t kBase = 64;       // 64..71
constexpr uint32_t kGdtrBase = 72, kIdtrBase = 73, kDr7 = 74, kRsp = 75, kRip = 76, kRflags = 77;
constexpr uint32_t kSysenterEsp = 79, kSysenterEip = 80;
constexpr uint32_t kGpa = 81, kInstrError = 82, kExitReason = 83, kExitIntrInfo = 84, kExitIntrError = 85;
constexpr uint32_t kIdtInfo = 86, kIdtError = 87, kExitInstrLen = 88, kExitInstrInfo = 89, kQualification = 90;
constexpr uint32_t kLinear = 91, kTscOffset = 92, kPat = 117;
} // namespace hvslot

// VMX bits the translation reads.
constexpr uint64_t kCr0Pe = 1ull << 0, kCr0Ne = 1ull << 5, kCr0Nw = 1ull << 29, kCr0Cd = 1ull << 30;
constexpr uint64_t kCr4Vmxe = 1ull << 13;
constexpr uint64_t kEferLme = 1ull << 8, kEferLma = 1ull << 10, kEferSvme = 1ull << 12;
constexpr uint64_t kRflagsFixed = 1ull << 1, kRflagsTf = 1ull << 8, kRflagsVm = 1ull << 17, kRflagsRf = 1ull << 16;
constexpr uint32_t kVmxEntryIa32e = 1u << 9;
constexpr uint32_t kVmxArUnusable = 1u << 16;
constexpr uint64_t kHvPatDefault = 0x0007040600070406ull;

// A control slot's write (1..5) inside the capability words; any other slot: true.
bool hvSlotWriteAllowed(uint32_t slot, uint64_t value, const uint64_t caps[kHvCapCount]);
// What VM entry checks here before the VMCB is built: the activity state is active. False: exit 0x80000021.
bool hvGuestStateEnterable(const uint64_t *vmcs);

// VMX access rights <-> VMCB attributes (unusable -> 0; not present -> unusable).
uint16_t hvSegAttrib(uint32_t accessRights);
uint32_t hvSegAccessRights(uint16_t attrib);
// VMX's CPL: 0 without CR0.PE, 3 in virtual-8086 mode, else SS.DPL.
uint8_t hvIntelCpl(uint64_t cr0, uint64_t rflags, uint32_t ssAccessRights);

// The save area from the slots (every field the slots own; not RAX, CR2 or DR6, which the register file owns).
void hvVmcbFromSlots(vmcb::Save &save, const uint64_t *vmcs);
// The VMCB interrupt-shadow word from the interruptibility slot.
uint32_t hvIntStateFromSlots(const uint64_t *vmcs);
// The slots from the save area after #VMEXIT, keeping what SVM can't hold (CR4.VMXE, CR0.NW, SS.DPL from the CPL,
// interruptibility bits 2+); intState is the VMCB's interrupt-shadow word.
void hvSlotsFromVmcb(uint64_t *vmcs, const vmcb::Save &save, uint32_t intState);

// Event injection: the VMX entry-interruption fields as VMCB EVENTINJ (AMD APM vol. 2 §15.20). Types 5 and 6
// (privileged and other software exceptions) are injected as SVM exceptions and type 4 as a software interrupt, with
// NRIP = RIP + the entry instruction length so the instruction isn't run again. Type 7 and invalid fields inject
// nothing.
struct HvEventInj {
	uint32_t eventInj;   // 0: nothing
	uint32_t error;
	bool soft;           // NRIP must be RIP + instrLen
	uint32_t instrLen;
};
HvEventInj hvEventInjFromSlots(const uint64_t *vmcs);
// VM entry consumes the event: the entry-interruption field's valid bit is cleared.
void hvEventInjConsumed(uint64_t *vmcs);

// The exit-information slots 81..91 (slot 92, the TSC offset, is not touched). exitIntInfo: the VMCB's EXITINTINFO,
// whose layout is VMX's IDT-vectoring information.
void hvExitInfoToSlots(uint64_t *vmcs, const HvVmxExit &exit, uint32_t exitIntInfo, uint32_t exitIntInfoError);

// The GPRs VMRUN doesn't hold, in the order HvSvmRun.S loads and stores them.
struct HvGuestGprs {
	uint64_t rbx, rcx, rdx, rsi, rdi, rbp, r8, r9, r10, r11, r12, r13, r14, r15;
};
// The register file (rw+0xc80, by hv_x86_reg_t) <-> the GPRs and RAX.
void hvGprsFromRegs(HvGuestGprs &gprs, uint64_t *rax, const uint64_t regs[kHvRegCount]);
void hvRegsFromGprs(uint64_t regs[kHvRegCount], const HvGuestGprs &gprs, uint64_t rax);

} // namespace RyzentoshCPUModel
