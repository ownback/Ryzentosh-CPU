// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// RCPU_HOT_INLINE marks the helpers MachineIdle and the latency setters use (docs/LLMs/decisions/
// ADR-0002-cstates-pmkextregister.md §5.5, §5.6, H7). They are always inlined, so the idle path calls nothing but
// cpu_number and mach_absolute_time; plain `inline` doesn't guarantee that. No fact here.

#pragma once

#define RCPU_HOT_INLINE inline __attribute__((always_inline))
