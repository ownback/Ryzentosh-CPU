# FINDINGS: Ryzentosh-CPU

Measured facts that shape later work. Newest first.

## F-0001: The CPU boosts under macOS without CPU power management (2026-12-07)

**Question (Orchestrator, after the EFI#34 hardware run):** 24 busy threads reached only about 72 W and a few °C, so
does the 7900X3D fail to boost under macOS, which has no CPU power management for it (`machdep.xcpm.mode` = 0)?

**Answer: no, it boosts, single-core and all-core.** The low power came from the light test load, not from missing
boost.

**Method:**
- `tools/pcheck/cpufreq.c` measures the effective core clock from user space, with no kernel help.
- It runs a chain of dependent 64-bit ADDs, which retire at one per cycle on Zen, and times the chain with the TSC.
  The TSC runs at a constant `machdep.tsc.frequency` = 4400 MHz, the 7900X3D's base clock.
- Check on a known CPU (the Dell's i5-2520M, base 2.5 GHz): it reads 2998 MHz, which is that CPU's turbo.

**Bench measurement** (25G241, live EFI = USB #35 on CPU #34, boot 05:04:05Z; `p-checks.sh` @99fb2dd, run
05:06–05:08Z):

| Condition | Effective clock | PCPT | TCXc |
|---|---|---|---|
| Idle (after 20 s settle) | n/a | 28.6 W | 49.1 °C |
| 1 thread | **5268 MHz** | n/a | n/a |
| 24 threads, 60 s | **4947 / 4958 / 4974 MHz** (min / median / max) | 73.7–77.5 W | 62.4–63.6 °C |
| 20 s after the load | n/a | 29.8 W | 52.8 °C |

- Single-core: 5.27 GHz, against 5.6 GHz specified for the frequency CCD. The 5.27 is a sample; the scheduler may
  have placed the thread on the V-cache CCD (5.0 GHz class).
- All-core: 4.96 GHz, 13 % above base.
- Boost is the CPU's own logic (CPB/PBO, firmware-controlled), so it works without an OS driver.

**Why the power stays far below the 162 W PPT:**
- A one-instruction-per-cycle scalar chain (or `yes`) draws little power per core.
- PPT-level power needs a high-IPC or vector workload (e.g. AVX-512 FMA). That isn't measured yet, so whether macOS
  can reach PPT is **open**.

**What this means for the post-0.1 power-management work:** there is no boost gap to close. The gaps that remain open
(not measured yet) are where a PM driver could matter:
1. **Idle power and C-states.** Idle is 28–30 W package and about 49–53 °C Tctl. Compare with the Linux idle baseline
   (bridge 0007, `rapl` and `k10temp`): if Linux idles clearly lower, macOS isn't reaching deep C-states without CPU
   PM (AppleACPICPU without X86PlatformPlugin control).
2. **Preferred-core and CCD-aware scheduling (X3D).** macOS doesn't know which CCD has the V-cache or which cores are
   the fastest (CPPC highest-performance ranking). Linux and Windows steer threads with CPPC and AMD's drivers.
   Possibly a real performance gap for cache-sensitive or latency-sensitive work. This needs a benchmark per CCD
   (`cpufreq` pinned per core isn't possible from user space on macOS, so it needs kernel help).
3. **Sustained heavy load.** Does an AVX/FMA load reach PPT (about 162 W) and the expected all-core clock, as on
   Linux? This needs a vector load generator.
4. **Energy policy.** There's no EPP/CPPC desired-performance request, so the CPU runs at firmware defaults
   (performance-biased). That's fine for a desktop; it matters for noise and idle.

**Evidence:** the full `p-checks.sh` output is in the Orchestrator report of 2026-12-07 ~05:09Z. The tool sources are
`tools/pcheck/`.
