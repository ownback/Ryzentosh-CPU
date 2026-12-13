// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// M2a stub (PR CPU#14, tests first): deliberately wrong, so test_hvmsr.cpp fails until M2b implements HvMsr.h (and adds
// the index table, numbers only, PROVENANCE.md).

#include "HvMsr.h"
#include "HvTraps.h"

namespace RyzentoshCPUModel {

uint32_t hvMsrNumber(uint32_t) { return 0; }
bool hvMsrIndexOf(uint32_t, uint32_t *) { return false; }
uint32_t hvDecodeManagedMsr(uint64_t, uint32_t *) { return kHvUnsupported; }
uint32_t hvDecodeMsrAccess(uint64_t, HvMsrAccess *) { return kHvUnsupported; }
bool hvMsrpmBit(uint32_t, uint32_t *, uint32_t *) { return false; }
HvMsrPassthrough hvMsrPassthrough(uint32_t, bool, bool) { return {false, false}; }
bool hvMsrpmApply(uint8_t *, uint32_t, bool, bool) { return false; }

} // namespace RyzentoshCPUModel
