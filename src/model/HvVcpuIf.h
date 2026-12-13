// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// The vCPU interface AppleHV shares with Hypervisor.framework (ADR-0004 §4.5, §4.8, §4.11; A0 Q5, A0b B9; ruling 5 on
// the M2b checkpoint, PR CPU#14): the RW and RO regions' layout, the 0x118-byte info block vm_create copies out, the
// VMX capability words it carries, the VMCS slot table, and thread trap 12's answer. Pure logic, host-testable,
// kernel-safe.
//
// Facts (AppleHV 3D8ED9BA, A0 Q5 and B9; H unless marked):
//  - The RW region: 64 slots of 0xE18 bytes, then 64 FP areas of fpSize bytes (rounded up to a page). The RO region: 64
//    slots of 0x6D8 bytes, 64 FP blocks, padding to a page, then 64 pages of 4 KiB (each vCPU's VM-exit MSR store
//    list, 16-byte {msr, value} entries). fpSize is CPUID.(0xD,0).ECX rounded up to 0x40, or 0x200 (FXSAVE) without
//    XSAVE. The RW region is mapped read-write into the task, the RO region and the commpage read-only.
//  - The info block: +0x00 0x38600 (where the RW FP areas start), +0x08 0x1B600 (the RO FP blocks), +0x10 fpSize, +0x18
//    the offset of the RO pages, +0x20 0x1000, +0x28.. the 17 capability words in HV_VMX_CAP_* order (pin, proc,
//    proc2, entry +0x40, exit +0x48, BASIC, TRUE pin/proc/entry/exit, MISC, CR0 fixed0/1, CR4 fixed0/1, VMCS_ENUM,
//    EPT_VPID_CAP), +0xb0 the preemption-timer frequency, +0xb8..+0x100 msr_info (0x48 bytes), +0x100 the RW region's
//    user address, +0x108 the RO region's, +0x110 the commpage's.
//  - The RW slot: +0x000 pending flags, +0x008 the VMCS cache (u64 per slot 0..92), +0x2f0 valid[2], +0x300 dirty[2],
//    +0x7d0 MSR values by index, +0xc50 their valid bits, +0xc68/+0xc70/+0xc78 TSC at the last exit, TSC offset,
//    TSC-relative value, +0xc80 the registers by hv_x86_reg_t (TPR 49 at +0xe08, XCR0 50 at +0xe10). The RO slot: +0x00
//    exec time, +0x08 idle time, +0x18 vCPU options, +0x20 ran, +0x30 entry failure, +0x34 exit reason, +0x58 the MSR
//    index -> store-list position bytes (0xff none), +0xe8 bit 0 DRs synced, +0xf0 "hide MOV-DR exiting", +0xf1
//    cap_allowed0[93], +0x3d9 cap_allowed1[93], +0x6c1 cap_valid[2].
//  - The VMCS slot table (vmcs_rlut, file offset 0x13260, 149 u16; re-derived from the binary, PROVENANCE.md): slots
//    1..14 are controls the kernel validates against the capability words, 15..80 guest state the client may write,
//    81..92 read-only exit information, 93..148 kernel-only (no cache word).
//  - The capability words (B9): AppleHV restricts the hardware's VMX MSRs by vmx_cap_constraints. A bit in the
//    constraint's high and low halves is configurable (the hardware's value is kept), in the high half only it is
//    forced to 1, in neither it is pinned to the legacy MSR's default-1 value (forced 0 in proc2).
// Design, not RE (ruling 5: advertise AppleHV's words; ADR §4.8: never a bit that isn't implemented):
//  - Each control word is AppleHV's restriction of an Intel CPU that has every configurable control (allowed-0 forced
//    bits and default-1 bits, allowed-1 those plus the configurable bits), then the configurable bits this backend
//    doesn't implement become allowed-0 (kHvCapNotImplemented): proc 27 (monitor trap flag); proc2 0 (virtualize APIC
//    accesses), 8 (APIC-register virtualization), 10 (PAUSE-loop exiting), 11 (RDRAND exiting), 14 (VMCS shadowing), 16
//    (RDSEED exiting), 22 (mode-based execute), 25 (TSC scaling); exit 12 and entry 13 (IA32_PERF_GLOBAL_CTRL). The
//    VMX-preemption timer (pin 6, exit 22) stays: the run loop synthesizes exit 52 from it (ruling 5).
//  - The TRUE words equal the restricted words. BASIC: revision 1, a 4 KiB VMCS, write-back, TRUE controls. MISC:
//    timer rate 5 (the timer counts at the TSC frequency >> 5), EFER.LMA stored, no CR3-target values, and no
//    activity state but active (2d: SVM has no HLT entry state; HvVmcsState.h).
//    CR0 fixed0 NE, fixed1 all; CR4 fixed0 none (VMXE means nothing on AMD), fixed1 bits 0-23 but VMXE. VMCS_ENUM
//    highest index 0x2e. EPT_VPID_CAP a 4-level walk with write-back. +0xb0 = the TSC frequency >> 5. msr_info zero.
//  - Thread trap 12 for slots 1..5 answers the control's capability word; for the other slots 0 / ~0.

#pragma once

#include <stdint.h>

namespace RyzentoshCPUModel {

constexpr uint32_t kHvVcpuMax = 64;
constexpr uint32_t kHvRwSlotBytes = 0xE18, kHvRoSlotBytes = 0x6D8, kHvRoPageBytes = 0x1000;
constexpr uint32_t kHvRwSlotsBytes = kHvVcpuMax * kHvRwSlotBytes;   // 0x38600
constexpr uint32_t kHvRoSlotsBytes = kHvVcpuMax * kHvRoSlotBytes;   // 0x1B600
constexpr uint32_t kHvInfoBytes = 0x118, kHvInfoWords = kHvInfoBytes / 8;
constexpr uint32_t kHvFxsaveAreaBytes = 0x200;

// RW slot.
constexpr uint32_t kHvRwFlags = 0x000, kHvRwCache = 0x008, kHvRwValid = 0x2f0, kHvRwDirty = 0x300;
constexpr uint32_t kHvRwMsrValues = 0x7d0, kHvRwMsrValid = 0xc50;
constexpr uint32_t kHvRwTscLastExit = 0xc68, kHvRwTscOffset = 0xc70, kHvRwTscRelative = 0xc78, kHvRwRegs = 0xc80;
// RO slot.
constexpr uint32_t kHvRoExecTime = 0x00, kHvRoIdleTime = 0x08, kHvRoOptions = 0x18, kHvRoRan = 0x20;
constexpr uint32_t kHvRoEntryFailure = 0x30, kHvRoExitReason = 0x34, kHvRoMsrPos = 0x58, kHvRoDrsSynced = 0xe8;
constexpr uint32_t kHvRoHideMovDr = 0xf0, kHvRoCapAllowed0 = 0xf1, kHvRoCapAllowed1 = 0x3d9, kHvRoCapValid = 0x6c1;
// Pending flags (the RW slot's first word).
constexpr uint64_t kHvPendVmcs = 0x1, kHvPendShadow = 0x2, kHvPendMsr = 0x4, kHvPendMisc = 0x8;
constexpr uint64_t kHvPendControls = 0x10, kHvPendXcr0 = 0x20, kHvPendDr = 0x40, kHvPendFp = 0x80;
constexpr uint64_t kHvPendTscRelative = 0x100;

// The MSR value transport and the TSC words (M2b 2e). The offsets above are A0 Q5's (AppleHV, H); what they mean is
// amdhv's, which speaks this framework ABI to real clients (Architect ruling 1 on e49d8ef). An AppleHV RE pass that
// differs changes these constants and their pins in test_hvvcpuif.cpp only.
//  - rw+0x7d0: one u64 per framework MSR index 0..0x8F (the "cache-type" indices; 0x90..0x99 travel through VMCS
//    slots), written by hv_vcpu_write_msr, read by hv_vcpu_read_msr while the index's valid bit is set.
// evidence: amdhv 627b9f1 kext/Source/core/Frontend.cpp:130,666 (M); AppleHV RE pending
constexpr uint32_t kHvRwMsrValueBytes = 8;
constexpr uint32_t kHvRwMsrCacheLast = 0x8F;
//  - rw+0xc50: the valid bitmap of those values, one bit per index, three u64 words.
// evidence: amdhv 627b9f1 kext/Source/core/Frontend.cpp:130,673 (M); AppleHV RE pending
constexpr uint32_t kHvRwMsrValidWords = 3;
//  - pending 0x4: the client wrote values into rw+0x7d0 (their valid bits set); the run applies every valid one.
// evidence: amdhv 627b9f1 kext/Source/core/Frontend.cpp:1143-1146 (M); AppleHV RE pending
constexpr uint64_t kHvPendMsrApply = kHvPendMsr;
//  - ro+0x58: one byte per index 0..0x8F, the managed MSR's position in the vCPU's RO page (the VM-exit MSR store
//    list), 0xff when the index isn't managed. A managed index's value is read from the list, so its cache valid bit
//    is kept clear.
// evidence: amdhv 627b9f1 kext/Source/core/Frontend.cpp:131,574,700,883 (M); AppleHV RE pending
constexpr uint8_t kHvRoMsrPosNone = 0xff;
//  - The RO page's store list: 16-byte entries, the MSR number (u32) at +0, its value (u64) at +8.
// evidence: amdhv 627b9f1 kext/Source/core/Frontend.cpp:181,880-881 (M); AppleHV RE pending
constexpr uint32_t kHvRoStoreEntryBytes = 16, kHvRoStoreEntryMsr = 0, kHvRoStoreEntryValue = 8;
//  - pending 0x100: hv_vcpu_set_tsc_relative wrote rw+0xc78; the run applies it once: guest TSC = hv_tsc_clock() +
//    that value (two's complement).
// evidence: amdhv 627b9f1 kext/Source/core/Frontend.cpp:133,1118-1128 and kext/Source/svm/TscOffset.hpp:4-30 (M);
// AppleHV RE pending
constexpr uint64_t kHvPendTscRelativeApply = kHvPendTscRelative;
//  - Task trap 7 (vm_sync_tsc): the argument is the TSC value every vCPU of the VM reads now.
// evidence: amdhv 627b9f1 kext/Source/core/Frontend.cpp:984-994 (M); AppleHV RE pending
//  - rw+0xc70: the TSC offset in force (slot 92's value); rw+0xc68: the guest TSC at the last exit (host TSC right
//    after #VMEXIT plus that offset). Design, not in amdhv (OPEN, Architect; AppleHV RE pending).
// hv_x86_reg_t.
constexpr uint32_t kHvRegRip = 0, kHvRegRflags = 1, kHvRegRax = 2, kHvRegR15 = 17, kHvRegCr0 = 36, kHvRegCr2 = 38;
constexpr uint32_t kHvRegDr0 = 41, kHvRegDr6 = 47, kHvRegDr7 = 48, kHvRegTpr = 49, kHvRegXcr0 = 50, kHvRegCount = 51;

// The VMCS slots.
constexpr uint32_t kHvSlotCount = 149, kHvSlotCached = 93;   // slots 0..92 have a cache word
constexpr uint32_t kHvSlotControlFirst = 1, kHvSlotControlLast = 14, kHvSlotGuestLast = 80, kHvSlotExitLast = 92;
enum class HvSlotClass : uint8_t { None, Control, Guest, ExitInfo, Kernel };
HvSlotClass hvSlotClass(uint32_t slot);
// The VMCS field encoding of a slot (0 for slot numbers >= 149).
uint16_t hvSlotField(uint32_t slot);
// The slot of a VMCS field, or 0.
uint32_t hvFieldSlot(uint32_t field);

// The regions' layout.
struct HvVcpuIfLayout {
	uint32_t fpSize;
	uint64_t rwBytes;
	uint64_t roPagesOffset;
	uint64_t roBytes;
};
HvVcpuIfLayout hvVcpuIfLayout(bool xsave, uint32_t cpuidD0Ecx);
// Offsets of vCPU `id`'s pieces in the regions.
uint64_t hvRwSlotOffset(uint32_t id);
uint64_t hvRwFpOffset(const HvVcpuIfLayout &l, uint32_t id);
uint64_t hvRoSlotOffset(uint32_t id);
uint64_t hvRoFpOffset(const HvVcpuIfLayout &l, uint32_t id);
uint64_t hvRoPageOffset(const HvVcpuIfLayout &l, uint32_t id);

// HV_VMX_CAP_*.
enum HvVmxCap : uint32_t {
	kHvCapPin, kHvCapProc, kHvCapProc2, kHvCapEntry, kHvCapExit, kHvCapBasic, kHvCapTruePin, kHvCapTrueProc,
	kHvCapTrueEntry, kHvCapTrueExit, kHvCapMisc, kHvCapCr0Fixed0, kHvCapCr0Fixed1, kHvCapCr4Fixed0, kHvCapCr4Fixed1,
	kHvCapVmcsEnum, kHvCapEptVpid, kHvCapCount
};

// AppleHV's vmx_cap_constraints (A0 Q5, B9), in HV_VMX_CAP_* order for the five control words.
constexpr uint64_t kHvB9Pin = 0x0000006900000040ull, kHvB9Proc = 0xF9F99E8C68F99684ull;
constexpr uint64_t kHvB9Proc2 = 0x02515def02515d4dull, kHvB9Exit = 0x0070120400501000ull;
constexpr uint64_t kHvB9Entry = 0x0000a20400002200ull;
// Intel's default-1 bits of the legacy control MSRs (SDM vol. 3 appendix A.3-A.5).
constexpr uint32_t kHvDefault1Pin = 0x16, kHvDefault1Proc = 0x0401E172u, kHvDefault1Exit = 0x00036DFFu;
constexpr uint32_t kHvDefault1Entry = 0x000011FFu;
// The configurable bits this backend doesn't implement (design, above).
constexpr uint32_t kHvNotImplProc = 1u << 27;
constexpr uint32_t kHvNotImplProc2 = (1u << 0) | (1u << 8) | (1u << 10) | (1u << 11) | (1u << 14) | (1u << 16) |
                                     (1u << 22) | (1u << 25);
constexpr uint32_t kHvNotImplExit = 1u << 12, kHvNotImplEntry = 1u << 13;
constexpr uint32_t kHvPreemptionTimerRate = 5;

// The 17 words.
void hvVmxCapWords(uint64_t out[kHvCapCount]);
uint64_t hvPreemptionTimerHz(uint64_t tscHz);

// The info block vm_create copies out.
void hvInfoBlock(uint64_t out[kHvInfoWords], const HvVcpuIfLayout &layout, const uint64_t caps[kHvCapCount],
                 uint64_t timerHz, uint64_t rwUva, uint64_t roUva, uint64_t commpageUva);

// Thread trap 12 (get_cap_write_vmcs): slot 1..92, else HV_BAD_ARGUMENT.
struct HvCapAnswer {
	uint64_t allowed0;
	uint64_t allowed1;
};
uint32_t hvCapWriteAnswer(uint64_t slot, const uint64_t caps[kHvCapCount], HvCapAnswer *out);

// Thread trap 7 (read a VMCS slot into the cache): slot 1..92, else HV_BAD_ARGUMENT.
uint32_t hvReadSlotCheck(uint64_t slot);

// A control value the caps allow: every allowed-0 bit set, no bit outside allowed-1.
bool hvControlAllowed(uint64_t cap, uint64_t value);

} // namespace RyzentoshCPUModel
