// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Illia Haidai (amdhv, from RyzenHV); modifications (c) 2026 Ryzentosh-CPU contributors
//
// The guest's XSAVE image before XRSTOR (ADR-0004 §4.9 "XRSTOR image", §4.10; M2b item 2d). Pure logic, host-testable,
// kernel-safe. Derived from amdhv policy/FpuState.hpp @ 627b9f1 (validArea, initArea; PROVENANCE.md).
//
// A #GP from XRSTOR in ring 0 is a kernel panic, so the kernel restores only an image it copied out of the shared RW
// region (single fetch, §4.9) and that passed this check on the copy, after hvGuestXsaveHeaderFix (HvXcr0.h):
//  - XSAVE: at least the 576 bytes of the legacy region and the header; standard form (XCOMP_BV 0) with XSTATE_BV a
//    subset of the restore mask, or, only when the CPU has XSAVEC, compacted form (XCOMP_BV bit 63, XSTATE_BV a subset
//    of XCOMP_BV, XCOMP_BV a subset of the mask | bit 63); header bytes 16..63 zero;
//  - both forms (and FXSAVE without XSAVE): MXCSR has no bit outside MXCSR_MASK (FXSAVE reports it at +28; 0 means the
//    default 0xFFBF).
// Changes from amdhv: the compacted form, MXCSR against MXCSR_MASK (amdhv checks bits 31:16 only), the FXSAVE layout.

#pragma once

#include <stdint.h>

namespace RyzentoshCPUModel {

constexpr uint32_t kHvXsaveLegacyBytes = 512, kHvXsaveHeaderEnd = 576;
constexpr uint32_t kHvXsaveXstateBv = 512, kHvXsaveXcompBv = 520;
constexpr uint32_t kHvFxFcw = 0, kHvFxMxcsr = 24, kHvFxMxcsrMask = 28;
constexpr uint32_t kHvMxcsrDefault = 0x1F80, kHvMxcsrMaskDefault = 0xFFBF;
constexpr uint16_t kHvFcwDefault = 0x037F;
constexpr uint64_t kHvXcompBvCompacted = 1ull << 63;

// MXCSR_MASK as FXSAVE reports it (0: the default).
uint32_t hvMxcsrMask(uint32_t reported);

// restoreMask: the components XRSTOR will be asked for (the guest XCR0 | SSE, HvXcr0.h); xsave false: FXRSTOR.
bool hvXsaveImageValid(const uint8_t *image, uint32_t bytes, bool xsave, uint64_t restoreMask, bool xsavec,
                       uint32_t mxcsrMask);

// A vCPU's first image: every component in its initial state (XSTATE_BV 0), FCW and MXCSR at their reset values so
// the FXSAVE form restores the same.
void hvXsaveImageInit(uint8_t *image, uint32_t bytes);

} // namespace RyzentoshCPUModel
