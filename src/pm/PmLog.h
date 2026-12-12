// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// The PM PlugIn's log (ADR-0002 §5.1, §5.7): os_log subsystem com.ryzentosh.cpu, category pm. The 25G241 kernel
// exports os_log_create through com.apple.kpi.libkern (KDK symbol set, checked 2026-12-12), so the PlugIn creates its
// own log object once, in start(), and falls back to OS_LOG_DEFAULT until then. Every line also carries the
// "RyzentoshCPUPM:" prefix, so it is found the same way in either case. Never used on the idle path.

#pragma once

#include <os/log.h>

namespace RcpuPm {

// The log object; OS_LOG_DEFAULT until initPmLog ran.
os_log_t pmLog();
// Creates the subsystem's log object once (the first caller wins; a concurrent second one keeps the first).
void initPmLog();

} // namespace RcpuPm

#define RCPU_PM_LOG(fmt, ...) os_log(RcpuPm::pmLog(), "RyzentoshCPUPM: " fmt, ##__VA_ARGS__)
// Only the gate's refusal line uses this: exactly one fault line per refusal (§5.3).
#define RCPU_PM_FAULT(fmt, ...) os_log_fault(RcpuPm::pmLog(), "RyzentoshCPUPM: " fmt, ##__VA_ARGS__)
