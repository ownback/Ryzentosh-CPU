# Provenance

Every file derived from third-party code gets one row. Study-only sources (Vermilion, NullMoth, nullarc, GPL amdgpu logic in non-GPL repos) are never copied.

| File | Source repo @ commit | Source path | License | What changed |
|---|---|---|---|---|
| `third_party/Lilu/Headers/kern_util.hpp`, `kern_config.hpp`, `kern_compat.hpp` | [acidanthera/Lilu](https://github.com/acidanthera/Lilu) @ tag 1.7.2 (`e4748cc`) | `Lilu/Headers/` | BSD-3-Clause (`third_party/Lilu/LICENSE.txt`) | Unmodified. The VirtualSMC SDK includes them; their inline code (e.g. `parseModuleVersion`) is compiled in, so the licence text ships in the release zip. The kext imports no Lilu symbol. |
| `third_party/VirtualSMCSDK/*.h*` | [acidanthera/VirtualSMC](https://github.com/acidanthera/VirtualSMC) @ tag 1.3.8 (`b15991d`) | `VirtualSMCSDK/` | BSD-3-Clause (`third_party/VirtualSMCSDK/LICENSE.txt`) | Unmodified. The plugin API RyzentoshCPU is built against. |

## Planned (nothing copied yet)

Sources an accepted design names as a future base. Nothing from them is in the tree yet. When a file is copied, it gets its own row in the table above, and the "studied, not copied" rows its design requires are added below.

| Source | License | Note |
|---|---|---|
| [nofendian17/amdhv](https://github.com/nofendian17/amdhv) @ `627b9f1` | MIT, `Copyright (c) 2026 Illia Haidai` (`LICENSE:3`) | A1's code base (ADR-0004 §3.3). Full history at 627b9f1: 219 commits, 2026-10-19 to 2026-12-06. GitHub contributors (API, 2026-12-08): nofendian17, OverlordDev, bluefield-creator, Astral420, suwardhana. Git author names as recorded: Nullable, OverlordDev, beni, beni nofendi anwar, Illia, Illia Haidai, Rog, Roger Dy, Bluefield, RyzenHV dev, Suwardhana. The tree has no copyright line besides `LICENSE:3`, which the README says is RyzenHV's and must be kept. All contributions are covered by the repository LICENSE, and no upstream issue is opened (Orchestrator, 2026-12-08, for every contributor). Each file copied later gets its own row above, plus `SPDX-License-Identifier: MIT` and that copyright line, and amdhv's LICENSE ships with the kext. The Apple-derived tables (`VmcsFields.def`, `HvSlots.hpp`, `HvMsrs.hpp`) are re-derived, not copied. At copy time a "studied, not copied" row for bhyve and KVM, which amdhv's comments cite, is due (ADR-0004 §3.3 condition 2). |

## Studied, not copied

| Source | License | What was used |
|---|---|---|
| [macos86/SMCProcessorAMD](https://github.com/macos86/SMCProcessorAMD) @ `9852d55` (tag 1.0.1, formerly lorys89), derived from trulyspinach/SMCAMDProcessor | BSD-3-Clause | Its key list only, to name what v0.1 drops (ADR-0001 §2). No code. |
| AppleMCEReporterDisabler 1.2 (acidanthera bugtracker #424 attachment) | none stated | Its behaviour (Ryzentosh-EFI RB-0003b §4). Nothing copied; the personality is written from Apple's 25G241 AppleIntelMCEReporter matching dictionary. |
| VirtualSMC 1.3.8 `Sensors/SMCProcessor`, `VirtualSMC/kern_keystore.cpp`, `kern_prov.cpp`, `kern_vsmcapi.cpp`; `Docs/SMCDumps/*`, `Docs/SMCKeysMacPro.html` | BSD-3-Clause | The plugin pattern (read-armed one-shot timer), the readAccess() calling context and ownership rules; the real-Mac key names, types and error codes. No code copied. |
| Linux `drivers/hwmon/k10temp.c`, `arch/x86/kernel/amd_node.c`, `arch/x86/kernel/cpu/amd.c`, `arch/x86/events/rapl.c`, `arch/x86/include/asm/msr-index.h` (linux-amdgpu `9437ee8`) | GPL-2.0 | Register facts only (addresses, bit fields, offsets): ADR-0001 §3. No code. |
| Linux `drivers/acpi/processor_idle.c`, `arch/x86/kernel/acpi/cstate.c`, `drivers/cpuidle/governors/teo.c` (torvalds/linux master, read 2026-12-07 for ADR-0002 §4.2) | GPL-2.0 | Behaviour facts only: the `_CST` entry rules, the FFH class and MWAIT sub-state probe (`acpi_processor_ffh_cstate_probe_cpu`), the HALT fallback, the residency factor 2. `src/model/CStateTable.*` and `IdleSelect.h` are written from ADR-0002 and the ACPI spec. No code or comments copied. |
| xnu `osfmk/i386/pmCPU.h`, `cpu_data.h`, `cpu_topology.h`, and the 25G241 KDK kernel's DWARF (`kernel.dSYM`) | APSL-2.0 (xnu); Apple KDK | Layout facts only: the struct sizes and member offsets of `pmDispatch_t`, `pmCallBacks_t`, `x86_lcpu` and `cpu_data.lcpu`, the signatures of the fields B1 uses, and the version 102 contract (ADR-0002 §3.1-3.2, H3). `src/model/PmLayout.h` declares its own structs and checks them against those numbers. No code, comments or bytes copied. |
| xnu `osfmk/mach-o/getsect.c`, `osfmk/i386/mp.h`, `osfmk/i386/cpu_number.h`, `iokit/Kernel/IOService.cpp`; the 25G241 SDK's Kernel.framework headers; the 25G241 KDK's IOACPIFamily, AppleACPIPlatform and kernel binaries | APSL-2.0 (xnu); Apple SDK/KDK | Signatures of the kernel-private functions `src/pm/PmAdapter.cpp` declares itself (`pmKextRegister`, `getsegbynamefromheader`, `getsectdatafromheader`, `ml_get_apicid`, `real_ncpus`, `cpu_number`), and three behaviour facts read as mnemonics: `getACPITableData` returns a borrowed object, `getMatchingServices` lists only matched services, AppleACPIPlatform registers its nubs asynchronously (ADR-0002 §12 items 15, 26). No code, comments or bytes copied. |
| The 25G241 KDK kernel's code (`pmKextRegister`, `pmCPUControl`, `setPop`, `pmGetLogicalCPU`, `pmInitComplete`) | Apple KDK | Function extents, masked offsets and SHA-256 digests of the masked bytes, plus three per-CPU displacements, symbol names and the LC_UUID. `tools/kshape/gen_pins.py` derives them into `src/model/KernelPins25G241.h` (ADR-0002 §5.3 steps 1 and 5). No code bytes, listings or comments copied; the disassembly stays in memory. |
