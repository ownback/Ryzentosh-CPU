# SPDX-License-Identifier: MIT
# RyzentoshCPU build. `make test` runs anywhere with a C++17 compiler (host unit tests of the pure model code).
# Everything else needs macOS with the Command Line Tools (kernel headers) and, for `symbols`, the pinned KDK.
# Nothing here loads a kext or writes outside build/.

CXX      ?= clang++
BUILD    := build
VERSION  := 0.1.0

MODEL_SRCS := $(wildcard src/model/*.cpp)
MODEL_HDRS := $(wildcard src/model/*.h)
KEXT_SRCS  := src/kext/RyzentoshCPU.cpp src/kext/SensorKeys.cpp src/kext/RyzentoshCPUMCEBlock.cpp
KEXT_HDRS  := $(wildcard src/kext/*.h) $(wildcard third_party/VirtualSMCSDK/*) $(wildcard third_party/Lilu/Headers/*)
TESTS      := $(wildcard tests/host/*.cpp)
TEST_HDRS  := $(wildcard tests/host/*.h)

WARN   := -Wall -Wextra -Werror -Wshadow
STRICT := $(WARN) -Wconversion -Wsign-conversion -fno-exceptions -fno-rtti -Wframe-larger-than=1024
STD    := -std=gnu++17

.PHONY: all test kext symbols kclink analyze package clean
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
KOBJS    := $(patsubst src/%.cpp,$(BUILD)/kobj/%.o,$(MODEL_SRCS) $(KEXT_SRCS)) $(BUILD)/kobj/kext/kmod_info.o

$(BUILD)/kobj/%.o: src/%.cpp $(MODEL_HDRS) $(KEXT_HDRS) Makefile
	@mkdir -p $(dir $@)
	$(CXX) $(STD) -fapple-kext $(STRICT) $(KFLAGS) $(TP_FLAGS) -c $< -o $@
$(BUILD)/kobj/kext/kmod_info.o: src/kext/kmod_info.c Makefile
	@mkdir -p $(dir $@)
	clang $(WARN) $(KFLAGS) -c $< -o $@

kext: $(KEXT)
$(KEXT): $(KOBJS) src/kext/Info.plist
	@rm -rf $@ && mkdir -p $@/Contents/MacOS
	ZERO_AR_DATE=1 $(CXX) -arch x86_64 -Xlinker -kext -Xlinker -oso_prefix -Xlinker $(CURDIR)/ -nostdlib -lkmodc++ -lkmod \
	  -lcc_kext -isysroot $(SDK) $(KOBJS) -o $@/Contents/MacOS/RyzentoshCPU
	@# The IOKit classes' metaclass constructors are static initializers by design (libkmodc++ runs them); the model
	@# code must have none.
	@! nm $(filter $(BUILD)/kobj/model/%,$(KOBJS)) | grep -E '__GLOBAL__sub_I|__cxx_global' || { echo "kext: static initializer in model code"; exit 1; }
	dsymutil $@/Contents/MacOS/RyzentoshCPU -o $(BUILD)/RyzentoshCPU.kext.dSYM
	strip -S $@/Contents/MacOS/RyzentoshCPU
	@! nm -ap $@/Contents/MacOS/RyzentoshCPU | grep -E ' (SO|OSO) ' || { echo "kext: debug map left in the binary"; exit 1; }
	@! strings -a $@/Contents/MacOS/RyzentoshCPU | grep -q '/Users/' || { echo "kext: a home path in the binary"; exit 1; }
	cp src/kext/Info.plist $@/Contents/Info.plist
	plutil -lint -s $@/Contents/Info.plist
	@echo "kext: $@ (not signed; OpenCore injection doesn't need a signature)"

# Every undefined symbol is exported by a library the Info.plist declares: Apple's from the pinned KDK, Lilu's and
# VirtualSMC's from the pinned release binaries (tools/kext/fetch-deps.sh, sha256-checked).
KDK ?= /Library/Developer/KDKs/KDK_26.7.1_25G241.kdk
symbols: $(KEXT)
	tools/kext/fetch-deps.sh $(BUILD)/deps
	tools/kext/check_symbols.sh $(KEXT) "$(KDK)" $(BUILD)/deps

# OpenCore's own linker on a copy of the boot KC, with Lilu and VirtualSMC injected first (local only).
kclink: $(KEXT)
	tools/kext/fetch-deps.sh $(BUILD)/deps
	tools/kext/kclink.sh $(KEXT) $(BUILD)/deps

analyze:
	for f in $(MODEL_SRCS); do \
	  $(CXX) $(STD) --analyze -Xclang -analyzer-werror -Xclang -analyzer-output=text $$f -o /dev/null || exit 1; \
	done
	for f in $(KEXT_SRCS); do \
	  $(CXX) $(STD) -fapple-kext $(KFLAGS) $(TP_FLAGS) --analyze -Xclang -analyzer-werror -Xclang -analyzer-output=text $$f -o /dev/null || exit 1; \
	done

# Release zip: the kext plus licences; sha256 next to it.
package: $(KEXT)
	@rm -rf $(BUILD)/pkg && mkdir -p $(BUILD)/pkg
	cp -R $(KEXT) $(BUILD)/pkg/
	cp LICENSE NOTICE.md PROVENANCE.md $(BUILD)/pkg/
	cd $(BUILD)/pkg && ZERO_AR_DATE=1 zip -qrX ../RyzentoshCPU-$(VERSION).zip .
	cd $(BUILD) && shasum -a 256 RyzentoshCPU-$(VERSION).zip | tee RyzentoshCPU-$(VERSION).zip.sha256

clean:
	rm -rf $(BUILD)
