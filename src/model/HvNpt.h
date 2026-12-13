// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// Nested paging and TLB coherence (ADR-0004 §4.7; M2b item 2c; Architect ruling 1 on the M2b checkpoint, PR CPU#14).
// Pure logic, host-testable, kernel-safe.
//
// NPT entries (AMD APM vol. 2 §15.25.5): the nested tables are long-mode page tables walked as user accesses, so every
// level sets U/S. A table entry is P|RW|US over the next table; a leaf is a 4 KiB PTE: P|US, RW when the protection
// has write, NX unless it has exec (the host runs with EFER.NXE). Memory type comes from the host PAT index 0 (WB)
// combined with the guest's. A protection without read still maps readable: NPT can't express write- or execute-only
// (design; Intel's EPT can, the framework's clients don't ask for it).
//
// ASIDs (APM §15.16): one per vCPU per physical CPU, handed out from a per-CPU counter. Reaching the CPU's limit starts
// a new generation with a full flush (TLB_CONTROL 1), so an ASID is only reused after everything was flushed. A vCPU
// keeps its ASID while it re-enters on the same CPU in the same generation; elsewhere it takes a fresh one, which needs
// no flush. Each address space has an NPT generation, bumped when a leaf is removed or loses rights: a vCPU that saw an
// older one flushes its ASID (TLB_CONTROL 3, or 1 without FlushByAsid) before the next VMRUN. A guest's
// vcpu_invalidate_tlb asks the same flush. The kernel kicks vCPUs in guest mode before it releases a page (HvMem).

#pragma once

#include <stdint.h>

namespace RyzentoshCPUModel {

constexpr uint64_t kNptPresent = 1ull << 0, kNptWrite = 1ull << 1, kNptUser = 1ull << 2;
constexpr uint64_t kNptNx = 1ull << 63;
constexpr uint64_t kNptAddrMask = 0x000FFFFFFFFFF000ull;
constexpr uint32_t kNptLevels = 4, kNptEntries = 512;

// The index of gpa's entry in the table at `level` (4: PML4 ... 1: PT).
uint32_t hvNptIndex(uint64_t gpa, uint32_t level);
uint64_t hvNptTableEntry(uint64_t tablePa);
// prot: HvMap.h's kHvMemRead/Write/Exec bits.
uint64_t hvNptLeaf(uint64_t pa, uint64_t prot);
// Whether replacing `before` with `after` (either may be 0, not present) removes a translation or a right, which
// needs the space's NPT generation bumped and the vCPUs kicked before the old page is released.
bool hvNptNeedsFlush(uint64_t before, uint64_t after);

struct HvAsidCpu {
	uint64_t generation;   // starts at 0: the first entry on a CPU starts generation 1 with a full flush
	uint32_t next;
};

struct HvAsidVcpu {
	int32_t cpu;           // -1 until the first entry
	uint32_t asid;
	uint64_t generation;
	uint64_t nptSeen;      // the space's NPT generation at the last flush or fresh ASID
};

struct HvAsidEntry {
	uint32_t asid;
	uint8_t tlbControl;    // HvVmcb.h kTlbDoNothing, kTlbFlushAll, kTlbFlushAsid
};

// Before VMRUN on `cpu`, interrupts off. asidCount: CPUID 8000_000A EBX (ASIDs 1..asidCount-1 are usable).
// nptGeneration: the vCPU's space's. flushRequested: vcpu_invalidate_tlb since the last entry.
HvAsidEntry hvAsidOnEntry(HvAsidCpu &cpuState, int32_t cpu, uint32_t asidCount, bool flushByAsid, HvAsidVcpu &vcpu,
                          uint64_t nptGeneration, bool flushRequested);

} // namespace RyzentoshCPUModel
