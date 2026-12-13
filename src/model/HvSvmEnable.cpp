// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// When SVM is on (HvSvmEnable.h).

#include "HvSvmEnable.h"

namespace RyzentoshCPUModel {

HvSvmChange hvSvmVmCreated(HvSvmRefcount &refcount) {
	refcount.vms++;
	return refcount.vms == 1 ? HvSvmChange::EnableAll : HvSvmChange::None;
}

HvSvmChange hvSvmVmDestroyed(HvSvmRefcount &refcount) {
	if (refcount.vms == 0)
		return HvSvmChange::None;
	refcount.vms--;
	return refcount.vms == 0 ? HvSvmChange::DisableAll : HvSvmChange::None;
}

HvSvmEnsure hvSvmEnsure(uint64_t eferNow, uint64_t hsaveNow, uint64_t hsaveWant) {
	HvSvmEnsure e = {false, eferNow, false, hsaveNow};
	if ((eferNow & kHvEferSvme) == 0) {
		e.writeEfer = true;
		e.efer = eferNow | kHvEferSvme;
	}
	if (hsaveNow != hsaveWant) {
		e.writeHsave = true;
		e.hsave = hsaveWant;
	}
	return e;
}

uint64_t hvSvmDisabledEfer(uint64_t efer) { return efer & ~kHvEferSvme; }

} // namespace RyzentoshCPUModel
