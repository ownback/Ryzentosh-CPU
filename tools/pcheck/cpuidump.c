// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// cpuidump: print the CPUID leaves the phase-2 designs depend on (ADR-0002 idle states, ADR-0004 SVM backend).
// Read-only, unprivileged. Bit names from the AMD APM vol. 3 (CPUID appendix).
#include <cpuid.h>
#include <stdio.h>

static void leaf(unsigned l, unsigned s, unsigned r[4]) { __cpuid_count(l, s, r[0], r[1], r[2], r[3]); }

static void bit(const char *name, unsigned reg, int b) { printf("  %-22s %u\n", name, (reg >> b) & 1u); }

int main(void) {
	unsigned r[4], max, maxx;
	leaf(0, 0, r); max = r[0];
	leaf(0x80000000u, 0, r); maxx = r[0];
	printf("max leaf 0x%x, max ext leaf 0x%x\n", max, maxx);

	leaf(1, 0, r);
	printf("leaf 1: eax=%08x ecx=%08x edx=%08x\n", r[0], r[2], r[3]);
	bit("MONITOR (ecx3)", r[2], 3); bit("x2APIC (ecx21)", r[2], 21); bit("TSC-deadline (ecx24)", r[2], 24);
	bit("XSAVE (ecx26)", r[2], 26); bit("OSXSAVE (ecx27)", r[2], 27); bit("hypervisor (ecx31)", r[2], 31);

	if (max >= 5) {
		leaf(5, 0, r);
		printf("leaf 5: eax=%08x ebx=%08x ecx=%08x edx=%08x\n", r[0], r[1], r[2], r[3]);
		bit("EMX (ecx0)", r[2], 0); bit("IBE (ecx1)", r[2], 1);
	}
	if (max >= 6) {
		leaf(6, 0, r);
		printf("leaf 6: eax=%08x ecx=%08x\n", r[0], r[2]);
		bit("ARAT (eax2)", r[0], 2); bit("EffFreq (ecx0)", r[2], 0);
	}
	if (max >= 7) {
		leaf(7, 0, r);
		printf("leaf 7.0: ebx=%08x ecx=%08x edx=%08x\n", r[1], r[2], r[3]);
		bit("AVX512F (ebx16)", r[1], 16);
	}
	if (max >= 0xd) {
		leaf(0xd, 0, r);
		printf("leaf d.0: xcr0_supported=%08x:%08x max_size=%u\n", r[3], r[0], r[2]);
		leaf(0xd, 1, r);
		printf("leaf d.1: eax=%08x (xsaveopt/xsavec/xgetbv1/xsaves bits 0-3)\n", r[0]);
	}
	leaf(0x80000001u, 0, r);
	printf("leaf 80000001: ecx=%08x edx=%08x\n", r[2], r[3]);
	bit("SVM (ecx2)", r[2], 2);
	if (maxx >= 0x80000007u) {
		leaf(0x80000007u, 0, r);
		printf("leaf 80000007: edx=%08x\n", r[3]);
		bit("TscInvariant (edx8)", r[3], 8); bit("CPB (edx9)", r[3], 9);
	}
	if (maxx >= 0x8000000au) {
		static const struct { const char *n; int b; } f[] = {
			{"NP", 0}, {"LbrVirt", 1}, {"SVML", 2}, {"NRIPS", 3}, {"TscRateMsr", 4}, {"VmcbClean", 5},
			{"FlushByAsid", 6}, {"DecodeAssists", 7}, {"PauseFilter", 10}, {"PauseFilterThreshold", 12},
			{"AVIC", 13}, {"VMSAVEvirt", 15}, {"VGIF", 16}, {"GMET", 17}, {"x2AVIC", 18}, {"SSSCheck", 19},
			{"SpecCtrl (V_SPEC_CTRL)", 20}, {"ROGPT", 21}, {"HOST_MCE_OVERRIDE", 23}, {"TlbiCtl", 24},
			{"VNMI", 25}, {"IbsVirt", 26}, {"ExtLvtOffsetFaultChg", 27}, {"VmcbAddrChkChg", 28},
			{"BusLockThreshold", 29}, {"IdleHltIntercept", 30}};
		leaf(0x8000000au, 0, r);
		printf("leaf 8000000a: eax=%08x (SVM rev %u) ebx=%08x (NASID %u) edx=%08x\n", r[0], r[0] & 0xff, r[1], r[1],
		       r[3]);
		for (unsigned i = 0; i < sizeof f / sizeof f[0]; i++) bit(f[i].n, r[3], f[i].b);
	}
	if (maxx >= 0x80000021u) {
		leaf(0x80000021u, 0, r);
		printf("leaf 80000021: eax=%08x\n", r[0]);
		bit("NoNestedDataBp (eax0)", r[0], 0); bit("LfenceAlwaysSerializing (eax2)", r[0], 2);
		bit("SmmPgCfgLock (eax3)", r[0], 3); bit("VERW_CLEAR (eax5)", r[0], 5); bit("NullSelectClearsBase (eax6)", r[0], 6);
		bit("AutomaticIBRS (eax8)", r[0], 8); bit("SBPB (eax27)", r[0], 27); bit("IBPB_BRTYPE (eax28)", r[0], 28);
		bit("SRSO_NO (eax29)", r[0], 29);
	}
	return 0;
}
