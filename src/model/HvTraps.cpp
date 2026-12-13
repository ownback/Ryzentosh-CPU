// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// The trap-table shape and the per-trap target check (ADR-0004 §4.2, §4.3; the facts are in HvTraps.h).
//
// NULL-target answers: task traps 1, 4 and 12 (A0 Q1) and thread trap 13 (RE addendum O13) are pinned:
// HV_NO_DEVICE. The others are ADR-0004 O25, open until the RE answers it; each refuses here without a pinned code:
//  - every other task trap but 0 answers HV_NO_DEVICE, A0's answer for "no VM" wherever it is recorded;
//  - every other thread trap without a vCPU on its thread answers HV_ERROR.

#include "HvTraps.h"

namespace RyzentoshCPUModel {

HvTrapTableCheck hvCheckTrapTable(const HvTrapFn *entries, uint32_t count, uint32_t *badIndex) {
	if (badIndex != nullptr)
		*badIndex = 0;
	if (count != kHvTrapCount)
		return HvTrapTableCheck::WrongCount;
	if (entries == nullptr)
		return HvTrapTableCheck::NullEntry;
	for (uint32_t i = 0; i < count; i++) {
		if (entries[i] == nullptr) {
			if (badIndex != nullptr)
				*badIndex = i;
			return HvTrapTableCheck::NullEntry;
		}
	}
	return HvTrapTableCheck::Ok;
}

HvTrapVerdict hvCheckTrap(HvTrapKind kind, uint32_t index, const void *target, bool backendDisabled) {
	if (index >= kHvTrapCount)
		return {false, kHvError};   // xnu never passes one (it checks the registered count); defensive
	if (kind == HvTrapKind::Task) {
		if (backendDisabled)
			return {false, kHvError};
		if (index == 0)
			return {true, kHvSuccess};   // vm_create: no VM yet; its own policy decides (§4.12)
		if (target == nullptr)
			return {false, kHvNoDevice};
		return {true, kHvSuccess};
	}
	if (target == nullptr)
		return {false, index == 3 || index == 4 || index == 10 || index == 13 ? kHvNoDevice : kHvError};   // O13; RE 2
	return {true, kHvSuccess};
}

} // namespace RyzentoshCPUModel
