// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// vm_create (task trap 0): the client policy and the argument rules, in AppleHV's order (ADR-0004 §4.12; A0 Q3; A1
// RE note Q3; criterion 4). Pure logic over an abstract platform, host-testable, kernel-safe.
//
// The order (AppleHV `TASK_TRAP_vm_create`, 25G241; each step runs only if every earlier one passed):
//  1. no proc (proc_self() NULL)                                              -> HV_ERROR
//  2. allowed = entitled com.apple.security.hypervisor, or, only for a client SDK <= 0x000a0fff, unsandboxed or
//     entitled com.apple.vm.hypervisor / com.apple.vm.device-access / com.apple.vm.networking.
//     not allowed, or kern.hv_disable != 0                                     -> HV_DENIED
//  3. not a 64-bit process (proc_is64bit)                                      -> HV_ERROR
//  4. copyin of the 16-byte {u64 flags; u64 info uptr} faults                  -> HV_FAULT
//  5. flags has HV_VM_ACCEL_APIC (bit 10): no in-kernel APIC before A2 (O13)   -> HV_ERROR
//  6. the task already has a VM (its hv target is set)                         -> HV_ERROR
// Then the VM is allocated (HvLimits.h: a full 256-VM table is HV_ERROR). There is no root check. Steps 5 and 6 give
// the same answer, so their relative order is not observable. The mitigation bits of `flags` (bit 0 and up, §4.13,
// O26) are HvMitigations.h's, applied after this check passes, with the entitlement rule for turning one off.

#pragma once

#include <stdint.h>

#include "HvTraps.h"

namespace RyzentoshCPUModel {

constexpr uint32_t kHvSdkLegacyMax = 0x000a0fffu;     // macOS 10.15.x: the last SDK with the legacy rule
constexpr uint64_t kHvVmAccelApic = 1ull << 10;       // HV_VM_ACCEL_APIC
constexpr uint32_t kHvVmCreateArgBytes = 16;          // {u64 flags; u64 info uptr}

struct HvVmCreateArgs {
	uint64_t flags;
	uint64_t infoUptr;   // the 0x118-byte info block is copied out here after the VM exists
};

enum class HvEntitlement : uint8_t { Hypervisor, VmHypervisor, VmDeviceAccess, VmNetworking, Count };
// "com.apple.security.hypervisor", "com.apple.vm.hypervisor", "com.apple.vm.device-access", "com.apple.vm.networking".
const char *hvEntitlementName(HvEntitlement e);

// One hook per kernel question, asked in the order above. The adapter answers them for the calling task.
struct HvVmCreatePlatform {
	void *ctx;
	bool (*hasProc)(void *ctx);
	bool (*hasEntitlement)(void *ctx, HvEntitlement e);   // any value but false counts (A0 Q3)
	uint32_t (*procSdk)(void *ctx);
	bool (*sandboxed)(void *ctx);
	int32_t (*hvDisable)(void *ctx);                      // kern.hv_disable
	bool (*is64Bit)(void *ctx);
	bool (*copyinArgs)(void *ctx, HvVmCreateArgs *out);   // false: the copyin faulted
	bool (*taskHasVm)(void *ctx);
};

// kHvSuccess: the VM may be allocated, *args holds the copied-in arguments. Otherwise the answer above.
uint32_t hvVmCreateCheck(const HvVmCreatePlatform &platform, HvVmCreateArgs *args);

// After the VM exists: the copyout of the 0x118-byte info block to args.infoUptr faulted -> HV_FAULT (A0 Q1: 0x08 for
// vm_create's copyin and copyout faults), and the VM is freed again.
uint32_t hvVmCreateCopyoutResult(bool copyoutOk);

} // namespace RyzentoshCPUModel
