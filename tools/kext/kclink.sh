#!/bin/sh
# SPDX-License-Identifier: MIT
# kclink.sh <kext> <deps>: links Lilu, VirtualSMC (the pinned release binaries in <deps>, see fetch-deps.sh), the kext
# and its two PlugIns (the MCE block and PM) into a COPY of this Mac's boot kernel collection with OpenCore's own
# injector (OpenCorePkg Utilities/TestKextInject), in the order OpenCore injects them at boot. Two more passes link each
# PlugIn alone, which proves it needs neither Lilu nor VirtualSMC. Nothing is booted. /System is only read (cp).
# Method from Ryzentosh-GPU tools/kext/kclink.sh (same project). Reuses its OpenCore 1.0.8 KextInject build when present;
# otherwise set KEXTINJECT to a built tool.
set -eu
KEXT=${1:?usage: kclink.sh <kext> <deps>}; DEPS=${2:?usage: kclink.sh <kext> <deps>}
ROOT=${RYZENTOSH_ROOT:-$HOME/Projects/Ryzentosh}
TOOL=${KEXTINJECT:-$ROOT/temp/gpu-kclink/OpenCorePkg/Utilities/TestKextInject/KextInject}
[ -x "$TOOL" ] || { echo "kclink: no KextInject at $TOOL (build it with Ryzentosh-GPU's kclink.sh or set KEXTINJECT)"; exit 2; }
KEXT=$(cd "$KEXT" && pwd); DEPS=$(cd "$DEPS" && pwd)
L="$DEPS/Lilu/Lilu.kext/Contents"; V="$DEPS/VirtualSMC/Kexts/VirtualSMC.kext/Contents"; K="$KEXT/Contents"
P="$K/PlugIns/RyzentoshCPUMCEBlock.kext/Contents"; M="$K/PlugIns/RyzentoshCPUPM.kext/Contents"
RUN=$(mktemp -d "${TMPDIR:-/tmp}/rcpu-kclink.XXXXXX"); trap 'rm -rf "$RUN"' EXIT
echo "kclink: boot KC copies of $(sw_vers -buildVersion)"

# check <log> <bundle dir> <binary name>: injected OK, every import resolved, none to address 0.
check() {
  id=$(/usr/libexec/PlistBuddy -c 'Print :CFBundleIdentifier' "$2/Info.plist")
  resolved=$(grep -cE "was resolved for kext $id to " "$1" || true)
  zero=$(grep -cE "was resolved for kext $id to 0+\$" "$1" || true)
  imports=$(nm -arch x86_64 -u "$2/MacOS/$3" | sort -u | wc -l | tr -d ' ')
  echo "kclink:   $3: $resolved of $imports imports resolved, $zero to address 0"
  grep -q "\[OK\] .*$3 injected - Success" "$1" && [ "$zero" = 0 ] && [ "$resolved" = "$imports" ]
}

# pass <name> <binary plist>...: one injection run into a fresh KC copy.
pass() {
  name=$1; shift
  cp /System/Library/KernelCollections/BootKernelExtensions.kc "$RUN/kc"
  set +e
  ( cd "$RUN" && "$TOOL" kc "$@" ) > "$RUN/$name.log" 2>&1
  rc=$?
  set -e
  echo "kclink: pass '$name' (tool exit $rc)"
  grep -E "\[(OK|FAIL)\].*(Lilu|VirtualSMC|RyzentoshCPU[A-Za-z]*) injected" "$RUN/$name.log" | \
    sed "s|$DEPS|<deps>|; s|$KEXT|<kext>|; s|^|kclink:   |"
}

ok=0
pass full "$L/MacOS/Lilu" "$L/Info.plist" "$V/MacOS/VirtualSMC" "$V/Info.plist" \
  "$K/MacOS/RyzentoshCPU" "$K/Info.plist" "$P/MacOS/RyzentoshCPUMCEBlock" "$P/Info.plist" \
  "$M/MacOS/RyzentoshCPUPM" "$M/Info.plist"
check "$RUN/full.log" "$K" RyzentoshCPU || ok=1
check "$RUN/full.log" "$P" RyzentoshCPUMCEBlock || ok=1
check "$RUN/full.log" "$M" RyzentoshCPUPM || ok=1
pass mceblock-alone "$P/MacOS/RyzentoshCPUMCEBlock" "$P/Info.plist"
check "$RUN/mceblock-alone.log" "$P" RyzentoshCPUMCEBlock || ok=1
pass pm-alone "$M/MacOS/RyzentoshCPUPM" "$M/Info.plist"
check "$RUN/pm-alone.log" "$M" RyzentoshCPUPM || ok=1
exit $ok
