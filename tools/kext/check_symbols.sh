#!/bin/sh
# SPDX-License-Identifier: MIT
# check_symbols.sh <kext> <KDK> <deps>: every undefined symbol of the kext's binary must be exported by one of the
# libraries its Info.plist declares. Apple's libraries come from the pinned KDK, Lilu and VirtualSMC from the release
# binaries fetch-deps.sh unpacked into <deps>. OpenCore resolves a missing data import to 0 without failing the link,
# so this is the guard for imports. Reads only.
set -eu
KEXT=${1:?usage}; KDK=${2:?usage}; DEPS=${3:?usage}
EXT="$KDK/System/Library/Extensions"
[ -d "$EXT" ] || { echo "symbols: no KDK at $KDK (set KDK=...)"; exit 2; }
BIN="$KEXT/Contents/MacOS/$(/usr/libexec/PlistBuddy -c 'Print :CFBundleExecutable' "$KEXT/Contents/Info.plist")"
TMP=$(mktemp -d "${TMPDIR:-/tmp}/rcpu-symbols.XXXXXX"); trap 'rm -rf "$TMP"' EXIT
libs=$(/usr/libexec/PlistBuddy -c 'Print :OSBundleLibraries' "$KEXT/Contents/Info.plist" | awk -F' = ' '/=/{gsub(/ /,"",$1); print $1}')
: > "$TMP/exports"
for id in $libs; do
  case "$id" in
    com.apple.kpi.iokit) f="$EXT/System.kext/PlugIns/IOKit.kext/IOKit";;
    com.apple.kpi.libkern) f="$EXT/System.kext/PlugIns/Libkern.kext/Libkern";;
    com.apple.kpi.mach) f="$EXT/System.kext/PlugIns/Mach.kext/Mach";;
    com.apple.kpi.bsd) f="$EXT/System.kext/PlugIns/BSDKernel.kext/BSDKernel";;
    com.apple.kpi.unsupported) f="$EXT/System.kext/PlugIns/Unsupported.kext/Unsupported";;
    com.apple.kpi.private) f="$EXT/System.kext/PlugIns/Private.kext/Private";;
    com.apple.iokit.IOACPIFamily) f="$EXT/IOACPIFamily.kext/Contents/MacOS/IOACPIFamily";;
    com.apple.iokit.IOPCIFamily) f="$EXT/IOPCIFamily.kext/Contents/MacOS/IOPCIFamily";;
    as.vit9696.Lilu) f="$DEPS/Lilu/Lilu.kext/Contents/MacOS/Lilu";;
    as.vit9696.VirtualSMC) f="$DEPS/VirtualSMC/Kexts/VirtualSMC.kext/Contents/MacOS/VirtualSMC";;
    *) echo "symbols: no mapping for $id"; exit 1;;
  esac
  [ -f "$f" ] || { echo "symbols: $f missing"; exit 1; }
  case "$id" in
    com.apple.kpi.*)  # symbol sets: every export is an indirect/re-exported external name
      nm -arch x86_64 -m "$f" | awk '{ for (i = 1; i < NF; i++) if ($i == "external") { print $(i + 1); break } }' \
        >> "$TMP/exports";;
    *)                # kexts: only what they define
      nm -arch x86_64 -gU "$f" | awk '{ print $NF }' >> "$TMP/exports";;
  esac
done
sort -u "$TMP/exports" -o "$TMP/exports"
nm -arch x86_64 -u "$BIN" | sort -u > "$TMP/imports"
missing=$(comm -23 "$TMP/imports" "$TMP/exports")
n=$(wc -l < "$TMP/imports" | tr -d ' ')
if [ -n "$missing" ]; then
  echo "symbols: imported but not exported by a declared library ($(echo "$missing" | wc -l | tr -d ' ') of $n):"
  echo "$missing" | c++filt | sed 's/^/  /'
  exit 1
fi
echo "symbols: all $n imports are exported by the declared libraries ($(echo $libs | tr '\n' ' '))"
