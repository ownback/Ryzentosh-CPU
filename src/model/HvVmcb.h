// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Illia Haidai (amdhv, from RyzenHV); modifications (c) 2026 Ryzentosh-CPU contributors
//
// The SVM Virtual Machine Control Block (AMD APM vol. 2 appendix B; amdhv svm/VMCB.hpp @ 627b9f1, PROVENANCE.md).
// Pure data, host-testable: every offset the backend uses is a static_assert, so a wrong one fails the build on any
// host. Changes from amdhv: the house namespace and naming; the intercept, interrupt-control and exit constants the
// backend needs for criterion 4 and the interrupt rules around VMRUN (PR-stage RE item 4: INTR, NMI and #MC
// intercepted; V_TPR and V_INTR_MASKING for the TPR, HvTpr.h); the decode-assist and NRIP feature bits.

#pragma once

#include <stddef.h>
#include <stdint.h>

namespace RyzentoshCPUModel {
namespace vmcb {

struct __attribute__((packed)) Seg {
	uint16_t selector;
	uint16_t attrib;   // VMCB format: segAttrib()
	uint32_t limit;
	uint64_t base;
};

// Control area, 0x000 .. 0x3FF.
struct __attribute__((packed)) Control {
	uint32_t interceptCr;   // 0x000: reads in 15:0, writes in 31:16
	uint32_t interceptDr;   // 0x004
	uint32_t interceptExc;  // 0x008
	uint32_t interceptVec3; // 0x00C
	uint32_t interceptVec4; // 0x010
	uint32_t interceptVec5; // 0x014
	uint8_t rsvd1[36];      // 0x018
	uint16_t pauseFilterThresh;  // 0x03C
	uint16_t pauseFilterCount;   // 0x03E
	uint64_t iopmBasePa;    // 0x040
	uint64_t msrpmBasePa;   // 0x048
	uint64_t tscOffset;     // 0x050
	uint32_t asid;          // 0x058
	uint8_t tlbCtl;         // 0x05C
	uint8_t rsvd2[3];       // 0x05D
	uint32_t intCtl;        // 0x060: V_TPR 3:0, V_IRQ 8, V_INTR_PRIO 19:16, V_IGN_TPR 20, V_INTR_MASKING 24
	uint32_t intVector;     // 0x064
	uint32_t intState;      // 0x068: bit 0 interrupt shadow
	uint32_t rsvd3;         // 0x06C
	uint64_t exitCode;      // 0x070
	uint64_t exitInfo1;     // 0x078
	uint64_t exitInfo2;     // 0x080
	uint32_t exitIntInfo;   // 0x088
	uint32_t exitIntInfoErr; // 0x08C
	uint64_t nestedCtl;     // 0x090: bit 0 NP_ENABLE
	uint64_t avicVapicBar;  // 0x098
	uint64_t ghcbGpa;       // 0x0A0
	uint32_t eventInj;      // 0x0A8
	uint32_t eventInjErr;   // 0x0AC
	uint64_t nestedCr3;     // 0x0B0
	uint64_t virtExt;       // 0x0B8
	uint32_t clean;         // 0x0C0
	uint32_t rsvd5;         // 0x0C4
	uint64_t nextRip;       // 0x0C8
	uint8_t insnLen;        // 0x0D0
	uint8_t insnBytes[15];  // 0x0D1
	uint8_t rsvd6[0x400 - 0x0E0];
};

// State save area at 0x400; the offsets below are relative to it.
struct __attribute__((packed)) Save {
	Seg es, cs, ss, ds, fs, gs, gdtr, ldtr, idtr, tr;   // 0x000 .. 0x09F
	uint8_t rsvd1[0xCB - 0xA0];
	uint8_t cpl;            // 0x0CB
	uint8_t rsvd2[4];
	uint64_t efer;          // 0x0D0
	uint8_t rsvd3[0x148 - 0x0D8];
	uint64_t cr4;           // 0x148
	uint64_t cr3;           // 0x150
	uint64_t cr0;           // 0x158
	uint64_t dr7;           // 0x160
	uint64_t dr6;           // 0x168
	uint64_t rflags;        // 0x170
	uint64_t rip;           // 0x178
	uint8_t rsvd4[0x1D8 - 0x180];
	uint64_t rsp;           // 0x1D8
	uint64_t sCet, ssp, isstAddr;   // 0x1E0 .. 0x1F0
	uint64_t rax;           // 0x1F8
	uint64_t star;          // 0x200
	uint64_t lstar;         // 0x208
	uint64_t cstar;         // 0x210
	uint64_t sfmask;        // 0x218
	uint64_t kernelGsBase;  // 0x220
	uint64_t sysenterCs;    // 0x228
	uint64_t sysenterEsp;   // 0x230
	uint64_t sysenterEip;   // 0x238
	uint64_t cr2;           // 0x240
	uint8_t rsvd5[0x268 - 0x248];
	uint64_t gPat;          // 0x268
	uint64_t dbgctl;        // 0x270
	uint64_t brFrom, brTo, lastExcFrom, lastExcTo;   // 0x278 .. 0x290
	uint8_t rsvd6[0x2E0 - 0x298];
	uint64_t specCtrl;      // 0x2E0
};

struct __attribute__((packed)) Vmcb {
	Control control;
	Save save;
	uint8_t pad[4096 - sizeof(Control) - sizeof(Save)];
};

static_assert(sizeof(Seg) == 16, "Seg");
static_assert(sizeof(Control) == 0x400, "Control is 1 KiB");
static_assert(sizeof(Vmcb) == 4096, "a VMCB is one page");
static_assert(offsetof(Vmcb, save) == 0x400, "the save area starts at 0x400");
static_assert(offsetof(Control, interceptVec3) == 0x00C && offsetof(Control, interceptVec4) == 0x010, "vectors");
static_assert(offsetof(Control, iopmBasePa) == 0x040 && offsetof(Control, msrpmBasePa) == 0x048, "permission maps");
static_assert(offsetof(Control, tscOffset) == 0x050 && offsetof(Control, asid) == 0x058, "tsc offset, asid");
static_assert(offsetof(Control, tlbCtl) == 0x05C && offsetof(Control, intCtl) == 0x060, "tlb, int ctl");
static_assert(offsetof(Control, intState) == 0x068 && offsetof(Control, exitCode) == 0x070, "int state, exit code");
static_assert(offsetof(Control, exitInfo1) == 0x078 && offsetof(Control, exitInfo2) == 0x080, "exit info");
static_assert(offsetof(Control, exitIntInfo) == 0x088 && offsetof(Control, nestedCtl) == 0x090, "exit int, np");
static_assert(offsetof(Control, eventInj) == 0x0A8 && offsetof(Control, nestedCr3) == 0x0B0, "event, ncr3");
static_assert(offsetof(Control, clean) == 0x0C0 && offsetof(Control, nextRip) == 0x0C8, "clean, nrip");
static_assert(offsetof(Control, insnLen) == 0x0D0, "decode assists");
static_assert(offsetof(Save, cs) == 0x010 && offsetof(Save, tr) == 0x090 && offsetof(Save, cpl) == 0x0CB, "segs");
static_assert(offsetof(Save, efer) == 0x0D0 && offsetof(Save, cr4) == 0x148 && offsetof(Save, cr0) == 0x158, "crs");
static_assert(offsetof(Save, dr7) == 0x160 && offsetof(Save, rflags) == 0x170 && offsetof(Save, rip) == 0x178, "rip");
static_assert(offsetof(Save, rsp) == 0x1D8 && offsetof(Save, rax) == 0x1F8 && offsetof(Save, star) == 0x200, "rax");
static_assert(offsetof(Save, kernelGsBase) == 0x220 && offsetof(Save, sysenterEip) == 0x238, "msrs");
static_assert(offsetof(Save, cr2) == 0x240 && offsetof(Save, gPat) == 0x268 && offsetof(Save, dbgctl) == 0x270, "pat");
static_assert(offsetof(Save, specCtrl) == 0x2E0, "spec ctrl");

// Intercept vector 3 (0x00C) and 4 (0x010).
constexpr uint32_t kV3Intr = 1u << 0, kV3Nmi = 1u << 1, kV3Smi = 1u << 2, kV3Init = 1u << 3, kV3Vintr = 1u << 4;
constexpr uint32_t kV3Cr0SelWrite = 1u << 5, kV3Rdpmc = 1u << 15, kV3Cpuid = 1u << 18, kV3Rsm = 1u << 19;
constexpr uint32_t kV3Iret = 1u << 20, kV3Invd = 1u << 22, kV3Pause = 1u << 23, kV3Hlt = 1u << 24;
constexpr uint32_t kV3Invlpga = 1u << 26, kV3Ioio = 1u << 27, kV3Msr = 1u << 28, kV3TaskSwitch = 1u << 29;
constexpr uint32_t kV3Shutdown = 1u << 31;
constexpr uint32_t kV4Vmrun = 1u << 0, kV4Vmmcall = 1u << 1, kV4Vmload = 1u << 2, kV4Vmsave = 1u << 3;
constexpr uint32_t kV4Stgi = 1u << 4, kV4Clgi = 1u << 5, kV4Skinit = 1u << 6, kV4Rdtscp = 1u << 7;
constexpr uint32_t kV4Wbinvd = 1u << 9, kV4Monitor = 1u << 10, kV4Mwait = 1u << 11, kV4MwaitCond = 1u << 12;
constexpr uint32_t kV4Xsetbv = 1u << 13;
// Exception intercepts (0x008): #MC (18) re-raised on the host (PR-stage RE item 4).
constexpr uint32_t kExcMc = 1u << 18;

constexpr uint32_t kIntCtlVTprMask = 0xFu;
constexpr uint32_t kIntCtlVIntrMasking = 1u << 24;
constexpr uint64_t kNestedCtlNpEnable = 1ull << 0;
constexpr uint8_t kTlbDoNothing = 0, kTlbFlushAll = 1, kTlbFlushAsid = 3;
constexpr uint64_t kExitExcMc = 0x52;

// CPUID Fn8000_000A EDX.
constexpr uint32_t kSvmFeatNp = 1u << 0, kSvmFeatNrips = 1u << 3, kSvmFeatVmcbClean = 1u << 5;
constexpr uint32_t kSvmFeatFlushByAsid = 1u << 6, kSvmFeatDecodeAssists = 1u << 7;

// VMX access-rights word -> VMCB attribute word.
constexpr uint16_t segAttrib(uint32_t accessRights) {
	return static_cast<uint16_t>((accessRights & 0xFFu) | ((accessRights >> 4) & 0xF00u));
}
// VMCB attribute word -> VMX access-rights word (unusable bit 16 when not present).
constexpr uint32_t segAccessRights(uint16_t attrib) {
	const uint32_t ar = (attrib & 0xFFu) | (static_cast<uint32_t>(attrib & 0xF00u) << 4);
	return (attrib & 0x80u) != 0 ? ar : ar | (1u << 16);
}

} // namespace vmcb
} // namespace RyzentoshCPUModel
