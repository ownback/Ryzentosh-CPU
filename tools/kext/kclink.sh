#!/bin/sh
# SPDX-License-Identifier: MIT
# kclink.sh <kext> <deps>: links Lilu, VirtualSMC (the pinned release binaries in <deps>, see fetch-deps.sh) and the
# kext into a COPY of this Mac's boot kernel collection with OpenCore's own injector (OpenCorePkg
# Utilities/TestKextInject), in the order OpenCore injects them at boot. Nothing is booted. /System is only read (cp).
# Method from Ryzentosh-GPU tools/kext/kclink.sh (same project). Reuses its OpenCore 1.0.8 KextInject build when present;
# otherwise set KEXTINJECT to a built tool.
set -eu
KEXT=${1:?usage: kclink.sh <kext> <deps>}; DEPS=${2:?usage: kclink.sh <kext> <deps>}
ROOT=${RYZENTOSH_ROOT:-$HOME/Projects/Ryzentosh}
TOOL=${KEXTINJECT:-$ROOT/temp/gpu-kclink/OpenCorePkg/Utilities/TestKextInject/KextInject}
[ -x "$TOOL" ] || { echo "kclink: no KextInject at $TOOL (build it with Ryzentosh-GPU's kclink.sh or set KEXTINJECT)"; exit 2; }
KEXT=$(cd "$KEXT" && pwd); DEPS=$(cd "$DEPS" && pwd)
ID=$(/usr/libexec/PlistBuddy -c 'Print :CFBundleIdentifier' "$KEXT/Contents/Info.plist")
RUN=$(mktemp -d "${TMPDIR:-/tmp}/rcpu-kclink.XXXXXX"); trap 'rm -rf "$RUN"' EXIT
cp /System/Library/KernelCollections/BootKernelExtensions.kc "$RUN/kc"
echo "kclink: boot KC copy of $(sw_vers -buildVersion)"
L="$DEPS/Lilu/Lilu.kext/Contents"; V="$DEPS/VirtualSMC/Kexts/VirtualSMC.kext/Contents"; K="$KEXT/Contents"
set +e
( cd "$RUN" && "$TOOL" kc "$L/MacOS/Lilu" "$L/Info.plist" "$V/MacOS/VirtualSMC" "$V/Info.plist" \
    "$K/MacOS/RyzentoshCPU" "$K/Info.plist" ) > "$RUN/log.txt" 2>&1
rc=$?
set -e
grep -E "\[(OK|FAIL)\].*(Lilu|VirtualSMC|RyzentoshCPU) injected" "$RUN/log.txt" | sed "s|$DEPS|<deps>|; s|$KEXT|<kext>|"
resolved=$(grep -cE "was resolved for kext $ID to " "$RUN/log.txt" || true)
zero=$(grep -cE "was resolved for kext $ID to 0+\$" "$RUN/log.txt" || true)
imports=$(nm -arch x86_64 -u "$K/MacOS/RyzentoshCPU" | sort -u | wc -l | tr -d ' ')
echo "kclink: $resolved of $imports imports resolved, $zero to address 0; tool exit $rc"
grep -q "\[OK\] .*RyzentoshCPU injected - Success" "$RUN/log.txt" && [ "$zero" = 0 ] && [ "$resolved" = "$imports" ]
