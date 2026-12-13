# SPDX-License-Identifier: MIT
# RyzentoshCPU build. `make test` runs anywhere with a C++17 compiler (host unit tests of the pure model code).
# Everything else needs macOS with the Command Line Tools (kernel headers) and, for `symbols`, the pinned KDK.
# Nothing here loads a kext or writes outside build/, except `pins`, which rewrites src/model/KernelPins25G241.h.
# `pins` regenerates the build check's shape pins and PM layout facts from the pinned KDK kernel and its DWARF
# (tools/kshape/gen_pins.py, needs llvm-objdump, llvm-dwarfdump and llvm-nm); `shapes-check` regenerates them into
# build/ and diffs against the committed header. SHAPES_KERNEL and SHAPES_DWARF override the KDK paths. Neither is
# part of `make test` or CI.

CXX      ?= clang++
BUILD    := build
VERSION  := 0.1.0

# Test-only builds. VARIANT=<name> builds into build/<name>/ with that variant's defines for one PlugIn and a
# "-<name>" suffix on that PlugIn's CFBundleShortVersionString; CFBundleVersion and the bundle ids never change. Every
# target honours it, so `make VARIANT=c0 audit kclink` checks the C0 bundle without rebuilding it as another variant.
# `make <name>` builds one (and audits a PM one). No variant is ever selected by a boot-arg.
#
# The PM PlugIn's (ADR-0002 §8 C0 and C7, §12 items 16 and 29), which set PM_DEFS and make `audit` check that build
# (C0 mode for c0): c0, the dry run (RCPU_PM_DRYRUN); c7-*, one expected shape digest flipped (RCPU_PM_C7_PIN), so
# that check fails.
#
# The HV PlugIn's (ADR-0004 §3.2, §9 T1 and T16; A1 M1), which set HV_DEFS. The default build is the production one:
# it registers the trap tables and never publishes kern.hv_support (no VM can be created before M2). The publish
# runs from a thread call (Architect ruling 5 on PR CPU#14) only in these:
#   make hv-publish       build/hv-publish/RyzentoshCPU.kext, HV 0.1.0-hv-publish: the §3.2 publish (T1)
#   make hv-t16a-shape    build/hv-t16a-shape/...: the decoder expects one byte of the frame form changed (T16 a)
#   make hv-t16b-bounds   build/hv-t16b-bounds/...: the bounds check uses __DATA,__data (T16 b)
#   make hv-t16c-guard    build/hv-t16c-guard/...: the publish runs 30 s after start(), after the root mount (T16 c)
PM_VARIANTS := c0 c7-pmkextregister c7-pmcpucontrol c7-setpop
HV_VARIANTS := hv-publish hv-t16a-shape hv-t16b-bounds hv-t16c-guard
VARIANTS    := $(PM_VARIANTS) $(HV_VARIANTS)
VARIANT_DEFS_c0                := -DRCPU_PM_DRYRUN=1
VARIANT_DEFS_c7-pmkextregister := -DRCPU_PM_C7_PIN=1
VARIANT_DEFS_c7-pmcpucontrol   := -DRCPU_PM_C7_PIN=2
VARIANT_DEFS_c7-setpop         := -DRCPU_PM_C7_PIN=3
VARIANT_DEFS_hv-publish        := -DRCPU_HV_PUBLISH=1
VARIANT_DEFS_hv-t16a-shape     := -DRCPU_HV_PUBLISH=1 -DRCPU_HV_T16=1
VARIANT_DEFS_hv-t16b-bounds    := -DRCPU_HV_PUBLISH=1 -DRCPU_HV_T16=2
VARIANT_DEFS_hv-t16c-guard     := -DRCPU_HV_PUBLISH=1 -DRCPU_HV_T16=3
VARIANT  ?=
PM_SUFFIX :=
HV_SUFFIX :=
AUDIT_FLAGS :=
ifneq ($(VARIANT),)
ifeq ($(filter $(VARIANT),$(VARIANTS)),)
$(error VARIANT=$(VARIANT) is not one of: $(VARIANTS))
endif
ifeq ($(origin PM_DEFS),command line)
$(error VARIANT sets PM_DEFS; don't pass both)
endif
ifeq ($(origin HV_DEFS),command line)
$(error VARIANT sets HV_DEFS; don't pass both)
endif
BUILD     := $(BUILD)/$(VARIANT)
ifneq ($(filter $(VARIANT),$(PM_VARIANTS)),)
PM_DEFS   := $(VARIANT_DEFS_$(VARIANT))
PM_SUFFIX := -$(VARIANT)
else
HV_DEFS   := $(VARIANT_DEFS_$(VARIANT))
HV_SUFFIX := -$(VARIANT)
endif
ifeq ($(VARIANT),c0)
AUDIT_FLAGS := --c0
endif
# A release is never a test build: `package` refuses any VARIANT (the zip carries no variant suffix).
ifneq ($(filter package,$(MAKECMDGOALS)),)
$(error package builds the release; VARIANT=$(VARIANT) is a test build)
endif
else
# Only VARIANT sets HV_DEFS, from the command line or the environment alike: a publishing HV PlugIn always carries
# its variant's suffix, never the production name and version (the kext recipe checks the binary as well).
ifneq ($(strip $(HV_DEFS)),)
$(error HV_DEFS is set only by VARIANT=<one of: $(HV_VARIANTS)>)
endif
endif

MODEL_SRCS := $(wildcard src/model/*.cpp)
MODEL_HDRS := $(wildcard src/model/*.h)
KEXT_SRCS  := src/kext/RyzentoshCPU.cpp src/kext/RyzentoshCPUSysctl.cpp src/kext/SensorKeys.cpp
MCE_SRCS   := src/mceblock/RyzentoshCPUMCEBlock.cpp
PM_SRCS    := $(wildcard src/pm/*.cpp)
HV_SRCS    := $(wildcard src/hv/*.cpp)
# The HV PlugIn's assembler (the VMRUN stub, ADR-0004 §4.8), preprocessed by clang.
HV_ASM     := $(wildcard src/hv/*.S)
# The model code the sensor kext links: decoders, the power meter, the refresh policy and the SMC encoding; nothing
# of B1.
KEXT_MODEL := src/model/CpuIdentity.cpp src/model/ZenThermal.cpp src/model/PackagePower.cpp \
              src/model/RefreshPolicy.cpp src/model/SmcEncoding.cpp
# The model code the PM PlugIn links (ADR-0002 §5.2-§5.3): the gate and what it calls, nothing of the sensors.
PM_MODEL   := src/model/PmGate.cpp src/model/CStateTable.cpp src/model/CpuJoin.cpp src/model/Fadt.cpp \
              src/model/KernelShape.cpp src/model/Sha256.cpp
# The model code the HV PlugIn links (ADR-0004 §3.2, §4.2, §4.3): the probe gates, the start order, the publish and
# the trap checks, with KernelShape's slide and bounds arithmetic and the CPU identity decoder.
HV_MODEL   := src/model/HvProbe.cpp src/model/HvStart.cpp src/model/HvSupportPublish.cpp src/model/HvTraps.cpp \
              src/model/HvClientPolicy.cpp src/model/HvLimits.cpp src/model/HvMsr.cpp src/model/HvMsrCache.cpp src/model/HvPio.cpp \
              src/model/HvMap.cpp src/model/HvGuestMem.cpp src/model/HvExit.cpp src/model/HvXcr0.cpp \
              src/model/HvSvmEnable.cpp src/model/HvTpr.cpp src/model/HvMitigations.cpp src/model/HvVcpuIf.cpp \
              src/model/HvNpt.cpp src/model/HvSvmControls.cpp src/model/HvVmcsState.cpp src/model/HvFpu.cpp \
              src/model/HvDeadline.cpp src/model/HvGuestWalk.cpp src/model/HvTsc.cpp \
              src/model/KernelShape.cpp src/model/Sha256.cpp src/model/CpuIdentity.cpp
KEXT_HDRS  := $(wildcard src/kext/*.h) $(wildcard src/mceblock/*.h) $(wildcard src/pm/*.h) $(wildcard src/hv/*.h) \
              $(wildcard third_party/VirtualSMCSDK/*) \
              $(wildcard third_party/Lilu/Headers/*)
TESTS      := $(wildcard tests/host/*.cpp)
TEST_HDRS  := $(wildcard tests/host/*.h)

WARN   := -Wall -Wextra -Werror -Wshadow
STRICT := $(WARN) -Wconversion -Wsign-conversion -fno-exceptions -fno-rtti -Wframe-larger-than=1024
STD    := -std=gnu++17

.PHONY: all test kext symbols kclink analyze pcheck package clean pins shapes-check audit hvplist $(VARIANTS)
all: test kext

$(BUILD):
	@mkdir -p $@

# Unit tests under ASan and UBSan.
$(BUILD)/host_tests: $(MODEL_SRCS) $(MODEL_HDRS) $(TESTS) $(TEST_HDRS) | $(BUILD)
	$(CXX) $(STD) $(STRICT) -g -O1 -fsanitize=address,undefined -fno-sanitize-recover=undefined $(MODEL_SRCS) $(TESTS) -o $@

test: $(BUILD)/host_tests
	$(BUILD)/host_tests

# --- macOS only below -------------------------------------------------------------------------------------------
SDK      := $(shell xcrun --sdk macosx --show-sdk-path 2>/dev/null)
KERNEL_H := $(SDK)/System/Library/Frameworks/Kernel.framework/Headers
# The vendored SDK headers (third_party/, BSD-3-Clause) include Lilu's as <Headers/...> and VirtualSMC's as
# <VirtualSMCSDK/...>. PRODUCT_NAME/MODULE_VERSION are what Lilu's macros expect.
KFLAGS   := -arch x86_64 -mkernel -fno-builtin -nostdinc -DKERNEL -DKERNEL_PRIVATE -isysroot $(SDK) -isystem $(KERNEL_H) \
            -isystem $(shell $(CXX) -print-resource-dir 2>/dev/null)/include -Ithird_party/Lilu -Ithird_party \
            -DPRODUCT_NAME=RyzentoshCPU -DMODULE_VERSION=$(VERSION) -O2 -g -fdebug-prefix-map=$(CURDIR)=.
# The vendored headers aren't held to our -Wconversion bar.
TP_FLAGS := --system-header-prefix=Headers/ --system-header-prefix=VirtualSMCSDK/

KEXT     := $(BUILD)/RyzentoshCPU.kext
PLUGIN   := $(KEXT)/Contents/PlugIns/RyzentoshCPUMCEBlock.kext
PMPLUGIN := $(KEXT)/Contents/PlugIns/RyzentoshCPUPM.kext
HVPLUGIN := $(KEXT)/Contents/PlugIns/RyzentoshCPUHV.kext
# The sensor service: its model code, the kext sources, VirtualSMC. The MCE block PlugIn: its own class plus the CPU
# identity decoder, kernel KPIs only. The PM PlugIn (B1): its sources and the gate's model code, kernel KPIs only.
KOBJS    := $(patsubst src/%.cpp,$(BUILD)/kobj/%.o,$(KEXT_MODEL) $(KEXT_SRCS)) $(BUILD)/kobj/kmod_cpu.o
POBJS    := $(patsubst src/%.cpp,$(BUILD)/kobj/%.o,$(MCE_SRCS) src/model/CpuIdentity.cpp) $(BUILD)/kobj/kmod_mceblock.o
MOBJS    := $(patsubst src/%.cpp,$(BUILD)/kobj/%.o,$(PM_SRCS) $(PM_MODEL)) $(BUILD)/kobj/kmod_pm.o
# The HV PlugIn (A1): its sources and the HV model code, kernel KPIs only.
HOBJS    := $(patsubst src/%.cpp,$(BUILD)/kobj/%.o,$(HV_SRCS) $(HV_MODEL)) $(patsubst src/%.S,$(BUILD)/kobj/%.o,$(HV_ASM)) \
            $(BUILD)/kobj/kmod_hv.o
# Extra defines for the PM PlugIn's own sources only; VARIANT (above) sets them for the C0 and C7 builds, each into
# its own BUILD directory (RCPU_PM_DRYRUN and RCPU_PM_C7_PIN are read only in src/pm/PmAdapter.cpp).
PM_DEFS  ?=
# The same for the HV PlugIn's own sources (RCPU_HV_PUBLISH, RCPU_HV_T16: read only in src/hv/HvAdapter.cpp).
HV_DEFS  ?=
KLINK    := ZERO_AR_DATE=1 $(CXX) -arch x86_64 -Xlinker -kext -Xlinker -oso_prefix -Xlinker $(CURDIR)/ -nostdlib \
            -lkmodc++ -lkmod -lcc_kext -isysroot $(SDK)

# The PM sources rebuild when PM_DEFS changes, so a C0 build can't reuse the registering objects (and vice versa).
# The stamp is rewritten (at parse time) only when its content differs.
PM_DEFS_STAMP := $(BUILD)/kobj/pm/pm_defs
$(shell mkdir -p $(BUILD)/kobj/pm && { echo '$(PM_DEFS)' | cmp -s - $(PM_DEFS_STAMP) || echo '$(PM_DEFS)' > $(PM_DEFS_STAMP); })
HV_DEFS_STAMP := $(BUILD)/kobj/hv/hv_defs
$(shell mkdir -p $(BUILD)/kobj/hv && { echo '$(HV_DEFS)' | cmp -s - $(HV_DEFS_STAMP) || echo '$(HV_DEFS)' > $(HV_DEFS_STAMP); })
# Before the generic rule: make 3.81 (macOS) takes the first matching pattern.
$(BUILD)/kobj/pm/%.o: src/pm/%.cpp $(MODEL_HDRS) $(KEXT_HDRS) Makefile $(PM_DEFS_STAMP)
	@mkdir -p $(dir $@)
	$(CXX) $(STD) -fapple-kext $(STRICT) $(KFLAGS) $(TP_FLAGS) $(PM_DEFS) -c $< -o $@
$(BUILD)/kobj/hv/%.o: src/hv/%.cpp $(MODEL_HDRS) $(KEXT_HDRS) Makefile $(HV_DEFS_STAMP)
	@mkdir -p $(dir $@)
	$(CXX) $(STD) -fapple-kext $(STRICT) $(KFLAGS) $(TP_FLAGS) $(HV_DEFS) -c $< -o $@
$(BUILD)/kobj/hv/%.o: src/hv/%.S Makefile
	@mkdir -p $(dir $@)
	clang -x assembler-with-cpp -arch x86_64 -c $< -o $@
$(BUILD)/kobj/%.o: src/%.cpp $(MODEL_HDRS) $(KEXT_HDRS) Makefile
	@mkdir -p $(dir $@)
	$(CXX) $(STD) -fapple-kext $(STRICT) $(KFLAGS) $(TP_FLAGS) -c $< -o $@
$(BUILD)/kobj/kmod_cpu.o: src/kext/kmod_info.c Makefile
	@mkdir -p $(dir $@)
	clang $(WARN) $(KFLAGS) -DRCPU_BUNDLE_ID=com.ryzentosh.cpu -DRCPU_REFUSE_UNLOAD=1 -c $< -o $@
$(BUILD)/kobj/kmod_mceblock.o: src/kext/kmod_info.c Makefile
	@mkdir -p $(dir $@)
	clang $(WARN) $(KFLAGS) -DRCPU_BUNDLE_ID=com.ryzentosh.cpu.mceblock -DRCPU_REFUSE_UNLOAD=0 -c $< -o $@
# The PM PlugIn never unloads (ADR-0002 §7 Lifecycle): a registered table can't be withdrawn.
$(BUILD)/kobj/kmod_pm.o: src/kext/kmod_info.c Makefile
	@mkdir -p $(dir $@)
	clang $(WARN) $(KFLAGS) -DRCPU_BUNDLE_ID=com.ryzentosh.cpu.pm -DRCPU_REFUSE_UNLOAD=1 -c $< -o $@
# The HV PlugIn's stop routine is a runtime gate (ADR-0004 §4.2, Architect ruling 4): it unloads until
# hv_set_traps(HV_TASK_TRAP) is called, and never after (rcpu_hv_unload_allowed, src/hv/HvAdapter.cpp).
$(BUILD)/kobj/kmod_hv.o: src/kext/kmod_info.c Makefile
	@mkdir -p $(dir $@)
	clang $(WARN) $(KFLAGS) -DRCPU_BUNDLE_ID=com.ryzentosh.cpu.hv -DRCPU_UNLOAD_GATE=1 -c $< -o $@

# finish-binary <bundle> <name>: dSYM, strip, and the checks every shipped binary must pass.
define finish-binary
	dsymutil $(1)/Contents/MacOS/$(2) -o $(BUILD)/$(2).kext.dSYM
	strip -S $(1)/Contents/MacOS/$(2)
	@! nm -ap $(1)/Contents/MacOS/$(2) | grep -E ' (SO|OSO) ' || { echo "kext: debug map left in $(2)"; exit 1; }
	@! strings -a $(1)/Contents/MacOS/$(2) | grep -q '/Users/' || { echo "kext: a home path in $(2)"; exit 1; }
endef

# check-plist <plist> <bundle id> [suffix]: valid, the expected bundle id, and the Makefile's VERSION (which kmod_info
# takes); CFBundleShortVersionString is VERSION plus the suffix. CFBundleVersion never carries one: xnu's kext version
# grammar (OSKextParseVersionString: numbers, dots, an optional d/a/b/fc stage) has no '-' (ADR-0002 §12 item 29).
define check-plist
	plutil -lint -s $(1)
	@for k in CFBundleVersion OSBundleCompatibleVersion; do \
	  v=$$(/usr/libexec/PlistBuddy -c "Print :$$k" $(1)); \
	  [ "$$v" = "$(VERSION)" ] || { echo "kext: $(1) $$k is $$v, Makefile VERSION is $(VERSION)"; exit 1; }; \
	done
	@v=$$(/usr/libexec/PlistBuddy -c "Print :CFBundleShortVersionString" $(1)); \
	  [ "$$v" = "$(VERSION)$(3)" ] || { echo "kext: $(1) CFBundleShortVersionString is $$v, want $(VERSION)$(3)"; exit 1; }
	@[ "$$(/usr/libexec/PlistBuddy -c 'Print :CFBundleIdentifier' $(1))" = "$(2)" ] || { echo "kext: $(1) bundle id"; exit 1; }
endef

kext: $(KEXT)
$(KEXT): $(KOBJS) $(POBJS) $(MOBJS) $(HOBJS) src/kext/Info.plist src/mceblock/Info.plist src/pm/Info.plist \
         src/hv/Info.plist tools/kext/check_hv_plist.py
	@rm -rf $@ && mkdir -p $@/Contents/MacOS $(PLUGIN)/Contents/MacOS $(PMPLUGIN)/Contents/MacOS \
	  $(HVPLUGIN)/Contents/MacOS
	$(KLINK) $(KOBJS) -o $@/Contents/MacOS/RyzentoshCPU
	$(KLINK) $(POBJS) -o $(PLUGIN)/Contents/MacOS/RyzentoshCPUMCEBlock
	$(KLINK) $(MOBJS) -o $(PMPLUGIN)/Contents/MacOS/RyzentoshCPUPM
	$(KLINK) $(HOBJS) -o $(HVPLUGIN)/Contents/MacOS/RyzentoshCPUHV
	@# The IOKit classes' metaclass constructors are static initializers by design (libkmodc++ runs them); the model
	@# code must have none.
	@! nm $(sort $(filter $(BUILD)/kobj/model/%,$(KOBJS) $(POBJS) $(MOBJS) $(HOBJS))) | grep -E '__GLOBAL__sub_I|__cxx_global' || { echo "kext: static initializer in model code"; exit 1; }
	@# The PM PlugIn's own code has none either: its globals are constant-initialized (the hot path reads them).
	@! nm $(filter $(BUILD)/kobj/pm/Pm%,$(MOBJS)) | grep -E '__GLOBAL__sub_I|__cxx_global' || { echo "kext: static initializer in the PM PlugIn"; exit 1; }
	@# Nor the HV adapter: the trap tables, the callbacks and the sysctl OIDs are constant-initialized.
	@! nm $(filter $(BUILD)/kobj/hv/Hv%,$(HOBJS)) | grep -E '__GLOBAL__sub_I|__cxx_global' || { echo "kext: static initializer in the HV adapter"; exit 1; }
	@# The PlugIns must not depend on VirtualSMC or Lilu: they work without them (ADR-0001 §5, ADR-0002 §5.1,
	@# ADR-0004 §4.1).
	@! nm -u $(PLUGIN)/Contents/MacOS/RyzentoshCPUMCEBlock | grep -iE 'vsmc|virtualsmc|lilu' || { echo "kext: the MCE block imports VirtualSMC/Lilu"; exit 1; }
	@! nm -u $(PMPLUGIN)/Contents/MacOS/RyzentoshCPUPM | grep -iE 'vsmc|virtualsmc|lilu' || { echo "kext: the PM PlugIn imports VirtualSMC/Lilu"; exit 1; }
	@! nm -u $(HVPLUGIN)/Contents/MacOS/RyzentoshCPUHV | grep -iE 'vsmc|virtualsmc|lilu' || { echo "kext: the HV PlugIn imports VirtualSMC/Lilu"; exit 1; }
	@# The HV PlugIn never releases a trap table it registered (ADR-0004 §4.2).
	@! nm -u $(HVPLUGIN)/Contents/MacOS/RyzentoshCPUHV | grep -E '_hv_release_traps$$' || { echo "kext: the HV PlugIn imports hv_release_traps"; exit 1; }
	@# Only a test build publishes kern.hv_support (§3.2), and it carries its variant's suffix: an HV binary that
	@# imports hv_get_support under the production version fails the build.
	@[ -n "$(HV_SUFFIX)" ] || ! nm -u $(HVPLUGIN)/Contents/MacOS/RyzentoshCPUHV | grep -E '_hv_get_support$$' || { echo "kext: a publishing HV PlugIn without a variant suffix"; exit 1; }
	@# kmod_info names: each binary carries its own bundle id, never the unexpanded macro name.
	@strings -a $@/Contents/MacOS/RyzentoshCPU | grep -qx 'com.ryzentosh.cpu' || { echo "kext: kmod name of RyzentoshCPU"; exit 1; }
	@strings -a $(PLUGIN)/Contents/MacOS/RyzentoshCPUMCEBlock | grep -qx 'com.ryzentosh.cpu.mceblock' || { echo "kext: kmod name of the PlugIn"; exit 1; }
	@strings -a $(PMPLUGIN)/Contents/MacOS/RyzentoshCPUPM | grep -qx 'com.ryzentosh.cpu.pm' || { echo "kext: kmod name of the PM PlugIn"; exit 1; }
	@strings -a $(HVPLUGIN)/Contents/MacOS/RyzentoshCPUHV | grep -qx 'com.ryzentosh.cpu.hv' || { echo "kext: kmod name of the HV PlugIn"; exit 1; }
	@! strings -a $@/Contents/MacOS/RyzentoshCPU $(PLUGIN)/Contents/MacOS/RyzentoshCPUMCEBlock $(PMPLUGIN)/Contents/MacOS/RyzentoshCPUPM $(HVPLUGIN)/Contents/MacOS/RyzentoshCPUHV | grep -q RCPU_BUNDLE_ID || { echo "kext: unexpanded kmod name"; exit 1; }
	$(call finish-binary,$@,RyzentoshCPU)
	$(call finish-binary,$(PLUGIN),RyzentoshCPUMCEBlock)
	$(call finish-binary,$(PMPLUGIN),RyzentoshCPUPM)
	$(call finish-binary,$(HVPLUGIN),RyzentoshCPUHV)
	cp src/kext/Info.plist $@/Contents/Info.plist
	cp src/mceblock/Info.plist $(PLUGIN)/Contents/Info.plist
	cp src/pm/Info.plist $(PMPLUGIN)/Contents/Info.plist
	cp src/hv/Info.plist $(HVPLUGIN)/Contents/Info.plist
	$(if $(PM_SUFFIX),/usr/libexec/PlistBuddy -c "Set :CFBundleShortVersionString $(VERSION)$(PM_SUFFIX)" $(PMPLUGIN)/Contents/Info.plist)
	$(if $(HV_SUFFIX),/usr/libexec/PlistBuddy -c "Set :CFBundleShortVersionString $(VERSION)$(HV_SUFFIX)" $(HVPLUGIN)/Contents/Info.plist)
	$(call check-plist,$@/Contents/Info.plist,com.ryzentosh.cpu)
	$(call check-plist,$(PLUGIN)/Contents/Info.plist,com.ryzentosh.cpu.mceblock)
	$(call check-plist,$(PMPLUGIN)/Contents/Info.plist,com.ryzentosh.cpu.pm,$(PM_SUFFIX))
	$(call check-plist,$(HVPLUGIN)/Contents/Info.plist,com.ryzentosh.cpu.hv,$(HV_SUFFIX))
	$(PYTHON) -I tools/kext/check_hv_plist.py $(HVPLUGIN)/Contents/Info.plist
	@echo "kext: $@ with PlugIns/RyzentoshCPUMCEBlock.kext, PlugIns/RyzentoshCPUPM.kext and PlugIns/RyzentoshCPUHV.kext (not signed; OpenCore injection doesn't need a signature)"

# The HV personality check on the source plist (ADR-0004 §3.1, §4.1); runs anywhere with python3. `kext` checks the
# built one, `symbols` also against the KDK's AppleHV.
hvplist:
	$(PYTHON) -I tools/kext/check_hv_plist.py src/hv/Info.plist

# Every undefined symbol is exported by a library the Info.plist declares: Apple's from the pinned KDK, Lilu's and
# VirtualSMC's from the pinned release binaries (tools/kext/fetch-deps.sh, sha256-checked).
KDK ?= /Library/Developer/KDKs/KDK_26.7.1_25G241.kdk
symbols: $(KEXT)
	tools/kext/fetch-deps.sh $(BUILD)/deps
	tools/kext/check_symbols.sh $(KEXT) "$(KDK)" $(BUILD)/deps
	tools/kext/check_symbols.sh $(PLUGIN) "$(KDK)" $(BUILD)/deps
	tools/kext/check_symbols.sh $(PMPLUGIN) "$(KDK)" $(BUILD)/deps
	tools/kext/check_symbols.sh $(HVPLUGIN) "$(KDK)" $(BUILD)/deps
	$(PYTHON) -I tools/kext/check_hv_plist.py $(HVPLUGIN)/Contents/Info.plist \
	  --applehv "$(KDK)/System/Library/Extensions/AppleHV.kext/Contents/Info.plist"

# The build check's pins (ADR-0002 §5.3): from the KDK kernel's code and DWARF; offsets, lengths, digests and layout
# numbers only. The same input gives byte-identical output.
PYTHON        ?= python3
SHAPES_KERNEL ?= $(KDK)/System/Library/Kernels/kernel
SHAPES_DWARF  ?= $(SHAPES_KERNEL).dSYM/Contents/Resources/DWARF/kernel
PINS_HDR      := src/model/KernelPins25G241.h
GEN_PINS       = $(PYTHON) -I tools/kshape/gen_pins.py --kernel "$(SHAPES_KERNEL)" --dwarf "$(SHAPES_DWARF)"
pins:
	$(GEN_PINS) --out $(PINS_HDR)
shapes-check: | $(BUILD)
	$(GEN_PINS) --out $(BUILD)/KernelPins25G241.h
	diff -u $(PINS_HDR) $(BUILD)/KernelPins25G241.h
	@echo "shapes-check: $(PINS_HDR) matches the kernel"

# H7 (ADR-0002 §8, §12 item 28): MachineIdle calls only cpu_number and mach_absolute_time, the setters and getters
# nothing, none touches a lock, allocator, stack protector or mem*; for c0 also exactly one pmKextRegister call site
# and no full-registration hook.
audit: $(KEXT)
	tools/kext/audit.sh $(KEXT) $(AUDIT_FLAGS)

# The test-only builds: build/<name>/RyzentoshCPU.kext (a PM one audited). Check one further with
# `make VARIANT=<name> symbols kclink`.
$(PM_VARIANTS):
	$(MAKE) VARIANT=$@ kext audit
$(HV_VARIANTS):
	$(MAKE) VARIANT=$@ kext

# OpenCore's own linker on a copy of the boot KC: Lilu, VirtualSMC, RyzentoshCPU and the three PlugIns (full); then
# each PlugIn alone: mceblock-alone, pm-alone, hv-alone (local only). Every import must resolve, none to address 0;
# hv-alone lists each hv_* import's address (the kpi.private link proof, ADR-0004 O24).
kclink: $(KEXT)
	tools/kext/fetch-deps.sh $(BUILD)/deps
	tools/kext/kclink.sh $(KEXT) $(BUILD)/deps

# The bench check tools (tools/pcheck/, user space, x86_64): built here so CI catches a break before a bench run.
CC ?= clang
PCHECK_BINS := $(BUILD)/pcheck/smckey $(BUILD)/pcheck/cpufreq $(BUILD)/pcheck/vecload $(BUILD)/pcheck/cpuidump \
               $(BUILD)/pcheck/timerlat $(BUILD)/pcheck/wakeload
pcheck: $(PCHECK_BINS)
$(BUILD)/pcheck/smckey: tools/pcheck/smckey.c
	@mkdir -p $(@D)
	$(CC) -arch x86_64 -O1 $(WARN) -o $@ $< -framework IOKit -framework CoreFoundation
$(BUILD)/pcheck/cpufreq $(BUILD)/pcheck/vecload $(BUILD)/pcheck/cpuidump $(BUILD)/pcheck/timerlat $(BUILD)/pcheck/wakeload: $(BUILD)/pcheck/%: tools/pcheck/%.c
	@mkdir -p $(@D)
	$(CC) -arch x86_64 -O2 $(WARN) -o $@ $<

analyze:
	for f in $(MODEL_SRCS); do \
	  $(CXX) $(STD) --analyze -Xclang -analyzer-werror -Xclang -analyzer-output=text $$f -o /dev/null || exit 1; \
	done
	for f in $(KEXT_SRCS) $(MCE_SRCS) $(PM_SRCS); do \
	  $(CXX) $(STD) -fapple-kext $(KFLAGS) $(TP_FLAGS) $(PM_DEFS) --analyze -Xclang -analyzer-werror -Xclang -analyzer-output=text $$f -o /dev/null || exit 1; \
	done
	for f in $(HV_SRCS); do \
	  $(CXX) $(STD) -fapple-kext $(KFLAGS) $(TP_FLAGS) $(HV_DEFS) --analyze -Xclang -analyzer-werror -Xclang -analyzer-output=text $$f -o /dev/null || exit 1; \
	done

PKG_TIME := $(shell TZ=UTC git log -1 --format=%cd --date=format-local:%Y%m%d%H%M.%S 2>/dev/null || echo 202601010000.00)
# Release zip: the kext plus licences (ours, and the BSD-3-Clause texts of the vendored SDK headers compiled into it);
# sha256 next to it.
package: $(KEXT)
	@[ -z "$(VARIANT)" ] || { echo "package: VARIANT=$(VARIANT) is a test build"; exit 1; }
	@rm -rf $(BUILD)/pkg && mkdir -p $(BUILD)/pkg/third_party
	cp -R $(KEXT) $(BUILD)/pkg/
	cp LICENSE NOTICE.md PROVENANCE.md $(BUILD)/pkg/
	cp third_party/Lilu/LICENSE.txt $(BUILD)/pkg/third_party/Lilu-LICENSE.txt
	cp third_party/VirtualSMCSDK/LICENSE.txt $(BUILD)/pkg/third_party/VirtualSMC-LICENSE.txt
	@# Reproducible: fixed modes, every mtime = the commit time (UTC), entries in sorted order, no extra attributes.
	cd $(BUILD)/pkg && find . -type d -exec chmod 755 {} + && find . -type f -exec chmod 644 {} + && \
	  chmod 755 RyzentoshCPU.kext/Contents/MacOS/RyzentoshCPU \
	    RyzentoshCPU.kext/Contents/PlugIns/RyzentoshCPUMCEBlock.kext/Contents/MacOS/RyzentoshCPUMCEBlock \
	    RyzentoshCPU.kext/Contents/PlugIns/RyzentoshCPUPM.kext/Contents/MacOS/RyzentoshCPUPM \
	    RyzentoshCPU.kext/Contents/PlugIns/RyzentoshCPUHV.kext/Contents/MacOS/RyzentoshCPUHV && \
	  find . -exec env TZ=UTC touch -h -t $(PKG_TIME) {} + && \
	  find . -mindepth 1 | LC_ALL=C sort | TZ=UTC zip -qX -D ../RyzentoshCPU-$(VERSION).zip -@
	cd $(BUILD) && shasum -a 256 RyzentoshCPU-$(VERSION).zip | tee RyzentoshCPU-$(VERSION).zip.sha256

clean:
	rm -rf $(BUILD)
