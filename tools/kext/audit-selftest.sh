#!/bin/sh
# SPDX-License-Identifier: MIT
# audit-selftest.sh: the negative cases of audit.sh (ADR-0002 §8 H7, §12 items 33 and 34), on crafted Mach-O objects.
# Assembles a clean five-function object, which audit.sh must pass, and one object per forbidden instruction, which it
# must fail with exit 1 and the named rule. Needs clang (any host, target x86_64-apple-macos) and nm and otool (Apple's,
# or llvm-nm and llvm-otool, which this script uses when the Apple ones are absent). Reads and writes only a temp dir.
# Not part of `make test`: it needs the Mach-O assembler. Run it by hand after editing audit.sh.
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
TMP=$(mktemp -d "${TMPDIR:-/tmp}/rcpu-selftest.XXXXXX"); trap 'rm -rf "$TMP"' EXIT
if ! command -v otool >/dev/null 2>&1; then
  mkdir -p "$TMP/bin"; ln -s "$(command -v llvm-nm)" "$TMP/bin/nm"; ln -s "$(command -v llvm-otool)" "$TMP/bin/otool"
  PATH="$TMP/bin:$PATH"; export PATH
fi

# build <name> <instructions injected into rcpu_pm_set_max_bus_delay>
build() {
  d="$TMP/$1/K.kext/Contents/PlugIns/RyzentoshCPUPM.kext/Contents/MacOS"; mkdir -p "$d"
  cat > "$TMP/$1.s" <<ASM
	.text
	.globl	_rcpu_pm_machine_idle
_rcpu_pm_machine_idle:
	pushq	%rbp
	movq	%rsp, %rbp
	callq	_cpu_number
	sti
	hlt
	cli
	popq	%rbp
	retq
	.globl	_rcpu_pm_set_max_bus_delay
_rcpu_pm_set_max_bus_delay:
	$2
	retq
	.globl	_rcpu_pm_get_max_bus_delay
_rcpu_pm_get_max_bus_delay:
	movq	%rdi, %rax
	retq
	.globl	_rcpu_pm_set_max_int_delay
_rcpu_pm_set_max_int_delay:
	movq	%rdi, %rax
	retq
	.globl	_rcpu_pm_get_max_int_delay
_rcpu_pm_get_max_int_delay:
	movq	%rdi, %rax
	retq
	.subsections_via_symbols
ASM
  clang -c -target x86_64-apple-macos12 -x assembler "$TMP/$1.s" -o "$d/RyzentoshCPUPM"
}

bad=0
build clean "nop"
if "$HERE/audit.sh" "$TMP/clean/K.kext" >"$TMP/clean.out" 2>&1; then echo "selftest: ok   clean object passes"
else echo "selftest: FAIL clean object rejected"; cat "$TMP/clean.out"; bad=1; fi

i=0
while IFS='|' read -r label insn; do
  [ -n "$label" ] || continue
  i=$((i + 1)); build "n$i" "$insn"
  rc=0; "$HERE/audit.sh" "$TMP/n$i/K.kext" >"$TMP/n$i.out" 2>&1 || rc=$?
  if [ "$rc" = 1 ] && grep -q "audit: FAIL rcpu_pm_set_max_bus_delay" "$TMP/n$i.out"; then echo "selftest: ok   $label fails: $(grep -m1 "audit: FAIL" "$TMP/n$i.out" | sed "s/^audit: FAIL [a-z_]*: //")"
  else echo "selftest: FAIL $label: exit $rc, not rejected as a setter failure"; cat "$TMP/n$i.out"; bad=1; fi
done <<'CASES'
xmm operand|movaps %xmm0, %xmm1
ymm operand|vmovaps %ymm0, %ymm1
zmm operand|vmovaps %zmm0, %zmm1
mmx operand|movq %mm0, %mm1
mmx emms|emms
avx-512 mask register|kmovw %k1, %eax
x87 st operand|fadd %st(1), %st
x87 fld1|fld1
x87 fninit|fninit
ldmxcsr|ldmxcsr (%rsp)
vzeroupper|vzeroupper
xsave|xsave (%rsp)
popfq|popfq
pushfq; popfq|pushfq; popfq
iretq|iretq
sti; nop|sti; nop
sti; hlt; nop|sti; hlt; nop
sti before ret|sti
CASES
[ "$bad" = 0 ] && echo "selftest: pass" || { echo "selftest: FAILED"; exit 1; }
