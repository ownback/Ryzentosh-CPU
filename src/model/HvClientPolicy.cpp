// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// vm_create's client policy in AppleHV's order (HvClientPolicy.h).

#include "HvClientPolicy.h"

namespace RyzentoshCPUModel {

const char *hvEntitlementName(HvEntitlement e) {
	switch (e) {
	case HvEntitlement::Hypervisor:
		return "com.apple.security.hypervisor";
	case HvEntitlement::VmHypervisor:
		return "com.apple.vm.hypervisor";
	case HvEntitlement::VmDeviceAccess:
		return "com.apple.vm.device-access";
	case HvEntitlement::VmNetworking:
		return "com.apple.vm.networking";
	case HvEntitlement::Count:
		break;
	}
	return "";
}

uint32_t hvVmCreateCheck(const HvVmCreatePlatform &platform, HvVmCreateArgs *args) {
	void *c = platform.ctx;
	if (!platform.hasProc(c))
		return kHvError;
	bool allowed = platform.hasEntitlement(c, HvEntitlement::Hypervisor);
	if (!allowed && platform.procSdk(c) <= kHvSdkLegacyMax)
		allowed = !platform.sandboxed(c) || platform.hasEntitlement(c, HvEntitlement::VmHypervisor) ||
		          platform.hasEntitlement(c, HvEntitlement::VmDeviceAccess) ||
		          platform.hasEntitlement(c, HvEntitlement::VmNetworking);
	if (!allowed || platform.hvDisable(c) != 0)
		return kHvDenied;
	if (!platform.is64Bit(c))
		return kHvError;
	HvVmCreateArgs a = {0, 0};
	if (!platform.copyinArgs(c, &a))
		return kHvFault;
	if ((a.flags & kHvVmAccelApic) != 0)
		return kHvError;
	if (platform.taskHasVm(c))
		return kHvError;
	*args = a;
	return kHvSuccess;
}

uint32_t hvVmCreateCopyoutResult(bool copyoutOk) { return copyoutOk ? kHvSuccess : kHvFault; }

} // namespace RyzentoshCPUModel
