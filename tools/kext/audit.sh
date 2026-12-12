#!/bin/sh
# SPDX-License-Identifier: MIT
# audit.sh <kext> [--c0]: H7, the build audit of the linked PM PlugIn (ADR-0002 §8 H7, §12 items 6, 25 and 28).
# Reads only; needs nm and otool (Xcode Command Line Tools).
#
# Over the five functions the dispatch table points at:
#  - rcpu_pm_machine_idle (MachineIdle) calls or jumps to nothing but _cpu_number and _mach_absolute_time. Its own
#    branches, to addresses inside it, are fine.
#  - The four setters and getters call or jump to nothing at all.
#  - No indirect call or jump, no branch to an address outside the function.
#  - None references a lock, allocator, stack-protector or mem* symbol (lck_*, IOLock*, IOSimpleLock*, IOMalloc*,
#    kalloc*, kfree*, OSMalloc*, __stack_chk_*, memset, memcpy, bzero, __bzero, memmove).
#  - None touches floating point, vector or flags-restore state (§5.5: the kernel doesn't save it around MachineIdle):
#    no %xmm, %ymm, %zmm, %mm0-7, %k0-7 or x87 %st operand; no x87 mnemonic (f*, emms), ldmxcsr, stmxcsr, xsave*,
#    xrstor*, vzeroupper or vzeroall; no popf, popfq, iret or iretq (IF stays under the sti; hlt; cli rule below).
#  - Every sti is immediately followed by hlt and then cli (§5.5: IF=0 throughout except HLT's own window). As a
#    positive control, MachineIdle must hold at least one such sti; hlt; cli, else the disassembly wasn't understood.
# Two sources are checked, so neither can hide a call: the disassembly (branches, and symbols otool names) and the
# external relocations whose address lies inside a function (every import a function uses, data references
# included, even where otool prints a bare displacement).
#
# --c0, the dry-run build (§8 C0, §12 items 10, 16 and 28): the binary has exactly one call site of _pmKextRegister (a
# call or a jmp; the compiler emits tail jumps), the full-registration hook hookRegisterDispatch is absent, and the
# callbacks-only hook hookRegisterCallbacksOnly is present (so a stripped symbol table can't pass the absence check).
#
# Every failure is one line: "audit: FAIL <function>: <what> <target>". Exit 0 when every check passes.
set -eu
KEXT=${1:?usage: audit.sh <kext> [--c0]}; MODE=${2:-}
case "$MODE" in ""|--c0) ;; *) echo "usage: audit.sh <kext> [--c0]"; exit 2;; esac
BIN="$KEXT/Contents/PlugIns/RyzentoshCPUPM.kext/Contents/MacOS/RyzentoshCPUPM"
[ -f "$BIN" ] || { echo "audit: no PM PlugIn binary at $BIN"; exit 2; }
TMP=$(mktemp -d "${TMPDIR:-/tmp}/rcpu-audit.XXXXXX"); trap 'rm -rf "$TMP"' EXIT

nm -n "$BIN" > "$TMP/nm"
otool -tvV "$BIN" > "$TMP/dis"
otool -rv "$BIN" > "$TMP/rel"
# The end of __TEXT,__text bounds the last function.
otool -l "$BIN" | awk '
  $1 == "sectname" { s = $2 } $1 == "segname" { g = $2 }
  $1 == "addr" && s == "__text" && g == "__TEXT" { a = $2 }
  $1 == "size" && s == "__text" && g == "__TEXT" { print a, $2; exit }' > "$TMP/text"
[ -s "$TMP/text" ] || { echo "audit: no __TEXT,__text in $BIN"; exit 2; }

awk -v mode="$MODE" -v textfile="$TMP/text" -v nmfile="$TMP/nm" -v relfile="$TMP/rel" '
function hex(s,    i, c, v) {
  sub(/^0x/, "", s); v = 0
  for (i = 1; i <= length(s); i++) { c = index("0123456789abcdef", tolower(substr(s, i, 1))); v = v * 16 + c - 1 }
  return v
}
function forbidden(s) {
  return s ~ /^_lck_/ || s ~ /^_IOLock/ || s ~ /^_IOSimpleLock/ || s ~ /^_IOMalloc/ || s ~ /^_kalloc/ ||
         s ~ /^_kfree/ || s ~ /^_OSMalloc/ || s ~ /^___stack_chk_/ ||
         s == "_memset" || s == "_memcpy" || s == "_bzero" || s == "___bzero" || s == "_memmove"
}
# fnOf(addr): the audited function holding addr, or "".
function fnOf(a,    k) { for (k = 1; k <= nf; k++) if (a >= lo[k] && a < hi[k]) return fn[k]; return "" }
function allowed(f, s) { return f == "_rcpu_pm_machine_idle" && (s == "_cpu_number" || s == "_mach_absolute_time") }
function fail(f, what) { sub(/^_/, "", f); print "audit: FAIL " f ": " what; bad++ }
BEGIN {
  pmSites = 0; disSites = 0; bad = 0; lastF = ""; stiAt = ""
  nf = split("_rcpu_pm_machine_idle _rcpu_pm_set_max_bus_delay _rcpu_pm_get_max_bus_delay " \
             "_rcpu_pm_set_max_int_delay _rcpu_pm_get_max_int_delay", fn, " ")
  getline line < textfile; split(line, t, " "); textEnd = hex(t[1]) + hex(t[2])
  # Defined symbols in address order; a function ends at the next defined symbol above it, or at the end of __text.
  n = 0
  while ((getline line < nmfile) > 0) {
    m = split(line, w, " ")
    if (m == 3 && w[2] != "U") { n++; addr[n] = hex(w[1]); name[n] = w[3] }
  }
  for (k = 1; k <= nf; k++) {
    lo[k] = -1
    for (i = 1; i <= n; i++) if (name[i] == fn[k]) lo[k] = addr[i]
    if (lo[k] < 0) { fail(fn[k], "not found in the symbol table"); continue }
    hi[k] = textEnd
    for (i = 1; i <= n; i++) if (addr[i] > lo[k] && addr[i] < hi[k]) hi[k] = addr[i]
  }
  # External relocations: "<address> <pcrel> <length> <extern> <type> <scattered> <symbol>".
  while ((getline line < relfile) > 0) {
    m = split(line, w, " ")
    if (m < 7 || w[1] !~ /^[0-9a-f]+$/ || w[m - 3] != "True") continue
    s = w[m]
    if (s == "_pmKextRegister" && w[m - 2] == "BRANCH") pmSites++
    f = fnOf(hex(w[1]))
    if (f == "") continue
    if (allowed(f, s)) { used[f] = used[f] " " s; continue }
    fail(f, (forbidden(s) ? "references a forbidden symbol " : "imports ") s " (relocation at 0x" w[1] ")")
  }
}
# The disassembly: "<address>\t<mnemonic>\t<operands>[ ## comment]"; symbol labels end in ":".
/^[0-9a-f]+\t/ {
  split($0, c, "\t"); a = hex(c[1]); mn = c[2]; op = c[3]; sub(/[ \t]+$/, "", mn)
  if (mn ~ /^(call|jmp)/ && op ~ /^_pmKextRegister$/) disSites++
  f = fnOf(a)
  # sti; hlt; cli: a sequence still open when its function ends is a lone sti.
  if (f != lastF) {
    if (lastF != "" && sti[lastF]) fail(lastF, "sti at 0x" stiAt " not followed by hlt; cli (the function ends)")
    if (lastF != "") sti[lastF] = 0
    lastF = f
  }
  if (f == "") next
  insns[f]++
  if (sti[f] == 1) {
    if (mn == "hlt") sti[f] = 2
    else { fail(f, "sti at 0x" stiAt " followed by " mn ", not hlt; cli"); sti[f] = 0 }
  } else if (sti[f] == 2) {
    if (mn == "cli") stiHltCli[f]++
    else fail(f, "sti; hlt at 0x" stiAt " followed by " mn ", not cli")
    sti[f] = 0
  }
  if (mn == "sti") { sti[f] = 1; stiAt = c[1] }
  if (op ~ /%[xyz]mm[0-9]/) fail(f, "vector register operand in " mn " " op " at 0x" c[1])
  if (op ~ /%mm[0-7]/) fail(f, "MMX register operand in " mn " " op " at 0x" c[1])
  if (op ~ /%k[0-7]/) fail(f, "AVX-512 mask register operand in " mn " " op " at 0x" c[1])
  if (op ~ /%st($|[^a-z0-9])/) fail(f, "x87 register operand in " mn " " op " at 0x" c[1])
  if (mn ~ /^(f[a-z]|emms$|ldmxcsr$|stmxcsr$|vldmxcsr$|vstmxcsr$|vzero|xsave|xrstor)/)
    fail(f, "floating point or vector state instruction " mn " " op " at 0x" c[1])
  if (mn ~ /^(popf[wlq]?|iret[wlq]?)$/) fail(f, "flags-restoring instruction " mn " at 0x" c[1])
  rest = op; gsub(/[^A-Za-z0-9_]+/, " ", rest); m = split(rest, w, " ")
  for (i = 1; i <= m; i++) if (forbidden(w[i])) fail(f, "references a forbidden symbol " w[i] " at 0x" c[1])
  if (mn !~ /^(j|call|loop)/) next
  if (op ~ /^\*/) { fail(f, "indirect " mn " " op " at 0x" c[1]); next }
  if (op ~ /^0x[0-9a-f]+$/) {
    if (fnOf(hex(op)) != f) fail(f, mn " to 0x" substr(op, 3) " outside the function, at 0x" c[1])
    next
  }
  sub(/ .*/, "", op)
  if (!allowed(f, op)) fail(f, mn " " op " at 0x" c[1])
  else if (mn ~ /^call/) calls[f] = calls[f] " " op
}
END {
  if (lastF != "" && sti[lastF]) fail(lastF, "sti at 0x" stiAt " not followed by hlt; cli (the function ends)")
  if (stiHltCli["_rcpu_pm_machine_idle"] == 0)
    fail("_rcpu_pm_machine_idle", "no sti; hlt; cli in the disassembly (format not understood)")
  for (k = 1; k <= nf; k++) {
    f = fn[k]
    if (lo[k] < 0) continue
    if (insns[f] == 0) fail(f, "no instructions in the disassembly")
    out = f; sub(/^_/, "", out)
    cl = calls[f]; if (cl == "") cl = " none"
    printf "audit: %s: %d bytes, %d instructions, %d sti; hlt; cli, calls:%s\n", out, hi[k] - lo[k], insns[f], \
      stiHltCli[f], cl
  }
  # Positive control: MachineIdle must import _cpu_number through a relocation inside its range, else the
  # relocation addresses and the symbol addresses do not line up and the relocation check proved nothing.
  if (used["_rcpu_pm_machine_idle"] !~ / _cpu_number/)
    fail("_rcpu_pm_machine_idle", "its _cpu_number relocation is not inside its range (layout not understood)")
  if (disSites != pmSites) fail("binary", "_pmKextRegister call sites: " disSites " in the disassembly, " pmSites " relocations")
  if (mode == "--c0") {
    if (pmSites != 1) fail("binary", "C0 build with " pmSites " _pmKextRegister call sites, want exactly 1")
    for (i = 1; i <= n; i++) {
      if (name[i] ~ /hookRegisterDispatch/) fail("binary", "C0 build holds the full-registration hook " name[i])
      if (name[i] ~ /hookRegisterCallbacksOnly/) cb = 1
    }
    if (!cb) fail("binary", "C0 build without hookRegisterCallbacksOnly (symbols stripped? the absence check proves nothing)")
    if (!bad) print "audit: C0: 1 _pmKextRegister call site, no hookRegisterDispatch, hookRegisterCallbacksOnly present"
  } else {
    print "audit: _pmKextRegister call sites: " pmSites
  }
  if (bad) { print "audit: " bad " failure(s)"; exit 1 }
  if (mode == "--c0") print "audit: pass (hot path and C0 build)"; else print "audit: pass (hot path)"
}' "$TMP/dis"
