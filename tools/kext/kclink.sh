#!/bin/sh
# SPDX-License-Identifier: MIT
# kclink.sh <kext> <deps>: links Lilu, VirtualSMC (the pinned release binaries in <deps>, see fetch-deps.sh), the kext
# and its three PlugIns (the MCE block, PM and HV) into a COPY of this Mac's boot kernel collection with OpenCore's own
# injector (OpenCorePkg Utilities/TestKextInject), in the order OpenCore injects them at boot. Three more passes link
# each PlugIn alone, which proves it needs neither Lilu nor VirtualSMC. Nothing is booted. /System is only read (cp).
# The HV PlugIn's hv_* imports (com.apple.kpi.private) are listed with the address each resolved to, in both passes
# that link it: OpenCore resolves a missing import to 0 without failing the link, so a nonzero address for every one
# is the kpi.private link proof (ADR-0004 §4.1, O24).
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
H="$K/PlugIns/RyzentoshCPUHV.kext/Contents"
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

# hvsyms <log>: every _hv_* import of the HV PlugIn, with the address it resolved to; fails if one is missing or 0.
hvsyms() {
  id=com.ryzentosh.cpu.hv
  n=0; bad=0
  for sym in $(nm -arch x86_64 -u "$H/MacOS/RyzentoshCPUHV" | grep -E '^_hv_' | sort -u); do
    n=$((n + 1))
    addr=$(grep -E "^.*$sym was resolved for kext $id to " "$1" | sed -E 's/.* to //' | tail -n 1)
    echo "kclink:     $sym -> ${addr:-unresolved}"
    # The same zero test as check(): an address of only 0 digits.
    if [ -z "$addr" ] || echo "$addr" | grep -qE '^0+$'; then bad=1; fi
  done
  echo "kclink:   RyzentoshCPUHV: $n hv_* imports, $( [ $bad = 0 ] && echo 'all nonzero' || echo 'NOT all nonzero')"
  [ "$n" -gt 0 ] && [ $bad = 0 ]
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
  "$M/MacOS/RyzentoshCPUPM" "$M/Info.plist" "$H/MacOS/RyzentoshCPUHV" "$H/Info.plist"
check "$RUN/full.log" "$K" RyzentoshCPU || ok=1
check "$RUN/full.log" "$P" RyzentoshCPUMCEBlock || ok=1
check "$RUN/full.log" "$M" RyzentoshCPUPM || ok=1
check "$RUN/full.log" "$H" RyzentoshCPUHV || ok=1
hvsyms "$RUN/full.log" || ok=1
pass mceblock-alone "$P/MacOS/RyzentoshCPUMCEBlock" "$P/Info.plist"
check "$RUN/mceblock-alone.log" "$P" RyzentoshCPUMCEBlock || ok=1
pass pm-alone "$M/MacOS/RyzentoshCPUPM" "$M/Info.plist"
check "$RUN/pm-alone.log" "$M" RyzentoshCPUPM || ok=1
pass hv-alone "$H/MacOS/RyzentoshCPUHV" "$H/Info.plist"
check "$RUN/hv-alone.log" "$H" RyzentoshCPUHV || ok=1
hvsyms "$RUN/hv-alone.log" || ok=1
exit $ok
