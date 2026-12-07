#!/bin/bash
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 ownback and the Ryzentosh contributors.
#
# p-checks.sh: the RyzentoshCPU v0.1 bench checks (ADR-0001 §8) after the CPU candidate boot. Read-only: no sudo, no
# kextload, no writes outside a temporary directory (it compiles tools/pcheck/smckey.c there and removes it). The only
# load it creates is the P5 CPU load (`yes > /dev/null` once per logical CPU, 60 s, always killed).
#
# Usage (on the bench, from a checkout at the tag): tools/pcheck/p-checks.sh
#   PCHECK_NO_LOAD=1 tools/pcheck/p-checks.sh   skips P5/P8 (no CPU load), e.g. for a dry run on another EFI
# Output: one line per check, PASS / FAIL / INFO, then a summary. Exit 0 only when no check FAILs.
# P6 (no CPU time without readers) and P7 (sleep/wake) are not covered here: P6 is by design and code review, P7 is
# in the RC checklist. P2b (board-id restored) is post-0.1.

set -u
HERE=$(cd "$(dirname "$0")" && pwd)
TMP=$(mktemp -d "${TMPDIR:-/tmp}/rcpu-pcheck.XXXXXX")
LOADPIDS=""
cleanup() {
	[ -n "$LOADPIDS" ] && kill $LOADPIDS 2>/dev/null
	rm -rf "$TMP"
}
trap cleanup EXIT INT TERM

FAILS=0
pass() { echo "PASS  $*"; }
fail() { echo "FAIL  $*"; FAILS=$((FAILS + 1)); }
info() { echo "INFO  $*"; }
# Float compare: fcmp A OP B (OP one of < <= > >=).
fcmp() { awk -v a="$1" -v b="$3" "BEGIN { exit !(a $2 b) }"; }

echo "RyzentoshCPU v0.1 P-checks on $(sw_vers -productVersion) ($(sw_vers -buildVersion)), $(date -u +%Y-%m-%dT%H:%M:%SZ)"
BOOT=$(sysctl -n kern.boottime | sed -E 's/^\{ sec = ([0-9]+),.*/\1/')
echo "boot: $(date -u -r "$BOOT" +%Y-%m-%dT%H:%M:%SZ), uptime $(( $(date +%s) - BOOT )) s"

# --- P0: one boot, no panic -----------------------------------------------------------------------------------------
banners=$(log show --last boot --style compact --predicate 'sender == "kernel" AND eventMessage CONTAINS "Darwin Kernel Version"' 2>/dev/null | grep -c "Darwin Kernel Version")
[ "$banners" = 1 ] && pass "P0 one kernel banner in this boot's log" || fail "P0 kernel banners in this boot's log: $banners (expected 1)"
touch -t "$(date -r $((BOOT - 900)) +%Y%m%d%H%M.%S)" "$TMP/since"
panics=$(find /Library/Logs/DiagnosticReports -maxdepth 1 \( -name '*.panic' -o -name 'panic-full-*' \) -newer "$TMP/since" 2>/dev/null | wc -l | tr -d ' ')
[ "$panics" = 0 ] && pass "P0 no panic report since 15 min before boot" || fail "P0 panic reports: $panics (see /Library/Logs/DiagnosticReports)"

# --- P1: loaded, attached as designed -------------------------------------------------------------------------------
LOADED=$(kmutil showloaded --list-only 2>/dev/null || kextstat -l 2>/dev/null)
has_loaded() { echo "$LOADED" | grep -q "[[:space:]]$1[[:space:](]"; }
has_loaded com.ryzentosh.cpu && pass "P1 com.ryzentosh.cpu loaded" || fail "P1 com.ryzentosh.cpu not loaded"
has_loaded com.ryzentosh.cpu.mceblock && pass "P1 com.ryzentosh.cpu.mceblock loaded" || fail "P1 com.ryzentosh.cpu.mceblock not loaded"
for old in SMCProcessorAMD AppleMCEReporterDisabler; do
	if echo "$LOADED" | grep -qi "$old"; then fail "P1 $old is loaded (the candidate removes it)"; else pass "P1 $old not loaded"; fi
done

SVC=$(ioreg -w0 -l -r -c RyzentoshCPU 2>/dev/null)
if [ -n "$SVC" ]; then
	path=$(ioreg -w0 -t -r -c RyzentoshCPU 2>/dev/null | head -1)
	echo "$path" | grep -q "GNBD@0" && pass "P1 RyzentoshCPU attached under GNBD@0" || info "P1 RyzentoshCPU path: $path"
	keys=$(echo "$SVC" | sed -nE 's/.*"SMCKeys" = "([^"]*)".*/\1/p' | head -1)
	[ "$keys" = "PCPT TCXc" ] && pass "P1 SMCKeys = \"$keys\"" || fail "P1 SMCKeys = \"$keys\" (expected \"PCPT TCXc\")"
	ccds=$(echo "$SVC" | sed -nE 's/.*"CCDTemperatureSensors" = ([0-9]+).*/\1/p' | head -1)
	[ "$ccds" = 2 ] && pass "P1 CCDTemperatureSensors = 2" || info "P1 CCDTemperatureSensors = ${ccds:-absent} (expected 2 on the 7900X3D; diagnostic only)"
else
	fail "P1 no RyzentoshCPU service in the IORegistry"
fi
ioreg -w0 -r -c RyzentoshCPUMCEBlock 2>/dev/null | grep -q RyzentoshCPUMCEBlock \
	&& pass "P1 RyzentoshCPUMCEBlock attached (IOPlatformExpertDevice)" || fail "P1 RyzentoshCPUMCEBlock not attached"

# --- P2: no Apple MCE reporter --------------------------------------------------------------------------------------
ioreg -w0 -r -c AppleIntelMCEInterruptController 2>/dev/null | grep -q AppleIntelMCEInterruptController \
	&& fail "P2 AppleIntelMCEInterruptController attached" || pass "P2 AppleIntelMCEInterruptController not attached"
echo "$LOADED" | grep -q "com.apple.driver.AppleIntelMCEReporter" \
	&& fail "P2 AppleIntelMCEReporter loaded" || pass "P2 AppleIntelMCEReporter not loaded"
if ioreg -w0 -d1 -p IODeviceTree -l 2>/dev/null | grep -q '"board-id"'; then
	info "P2 the root has board-id: this run also exercises the block (P2b conditions)"
else
	info "P2 the root has no board-id (board-ix): P2 proves little on its own; P2b (board-id restored) is post-0.1"
fi

# --- P3: the keys, as a real Mac publishes them ---------------------------------------------------------------------
if ! cc -O1 -Wall -Wextra -o "$TMP/smckey" "$HERE/smckey.c" -framework IOKit -framework CoreFoundation 2>"$TMP/cc.log"; then
	fail "P3 couldn't build smckey: $(head -3 "$TMP/cc.log")"
	echo "summary: $FAILS failed"; exit 1
fi
SMCKEY="$TMP/smckey"
# field KEYLINE NAME: one key=value field of an smckey line.
field() { echo "$1" | tr ' ' '\n' | sed -n "s/^$2=//p"; }
read_val() { "$SMCKEY" "$1" 2>/dev/null; }

t=$(read_val TCXc); p=$(read_val PCPT)
echo "      $t"; echo "      $p"
[ "$(field "$t" type)" = sp78 ] && [ "$(field "$t" attr)" = 0x81 ] && [ "$(field "$t" size)" = 2 ] \
	&& pass "P3 TCXc sp78 attr 0x81 size 2" || fail "P3 TCXc: $t (expected sp78 attr 0x81 size 2)"
[ "$(field "$p" type)" = spa5 ] && [ "$(field "$p" attr)" = 0x81 ] && [ "$(field "$p" size)" = 2 ] \
	&& pass "P3 PCPT spa5 attr 0x81 size 2" || fail "P3 PCPT: $p (expected spa5 attr 0x81 size 2)"
for k in TC0P TC0E FCPE; do
	read_val $k >/dev/null && info "P3 $k exists (served by something else? RyzentoshCPU doesn't publish it)" || pass "P3 $k absent (not ours; SMCProcessorAMD's are gone)"
done

# Reads refresh the cache 10 ms later, so a value is one read old: sample pairs 0.3 s apart and use the second.
pair() {
	read_val "$1" >/dev/null; sleep 0.3; field "$(read_val "$1")" value
}

# --- P4: idle -------------------------------------------------------------------------------------------------------
sleep 2
tIdle=$(pair TCXc); pIdle=$(pair PCPT)
info "P4 idle: TCXc ${tIdle:-?} °C, PCPT ${pIdle:-?} W"
[ -n "$tIdle" ] && fcmp "$tIdle" ">=" 25 && fcmp "$tIdle" "<=" 65 \
	&& pass "P4 idle TCXc $tIdle °C in [25, 65] (compare with Linux k10temp Tctl at idle: expect within ±3 °C)" \
	|| fail "P4 idle TCXc ${tIdle:-unreadable} °C outside [25, 65]"
[ -n "$pIdle" ] && fcmp "$pIdle" ">=" 5 && fcmp "$pIdle" "<=" 80 \
	&& pass "P4 idle PCPT $pIdle W in [5, 80] (compare with Linux rapl package at idle: same order of magnitude)" \
	|| fail "P4 idle PCPT ${pIdle:-unreadable} W outside [5, 80]"

# --- P5 + P8: 60 s all-core load ------------------------------------------------------------------------------------
if [ "${PCHECK_NO_LOAD:-0}" = 1 ]; then
	info "P5/P8 skipped (PCHECK_NO_LOAD=1)"
else
N=$(sysctl -n hw.logicalcpu)
info "P5 load: $N × yes > /dev/null for 60 s"
for _ in $(seq 1 "$N"); do yes > /dev/null & LOADPIDS="$LOADPIDS $!"; done
sleep 30
# P8: the first read after 30 s of silence returns the value cached by the last idle read; the next one is current.
t8a=$(field "$(read_val TCXc)" value); sleep 0.3; t8b=$(field "$(read_val TCXc)" value)
p8a=$(field "$(read_val PCPT)" value); sleep 0.3; p8b=$(field "$(read_val PCPT)" value)
info "P8 first read after silence: TCXc $t8a → $t8b °C, PCPT $p8a → $p8b W (first ≈ idle, second ≈ load: documented staleness)"
tPeak=$t8b; pPeak=$p8b
for _ in 1 2 3 4 5; do
	sleep 5
	tv=$(pair TCXc); pv=$(pair PCPT)
	echo "      load: TCXc $tv °C, PCPT $pv W"
	[ -n "$tv" ] && fcmp "$tv" ">" "${tPeak:-0}" && tPeak=$tv
	[ -n "$pv" ] && fcmp "$pv" ">" "${pPeak:-0}" && pPeak=$pv
done
kill $LOADPIDS 2>/dev/null; wait $LOADPIDS 2>/dev/null; LOADPIDS=""
info "P5 peak: TCXc $tPeak °C, PCPT $pPeak W"
fcmp "$tPeak" ">=" "$(awk -v a="$tIdle" 'BEGIN{print a+10}')" && fcmp "$tPeak" "<=" 95 \
	&& pass "P5 TCXc rose to $tPeak °C (≥ idle + 10, ≤ 95; the 7900X3D's limit is 89 °C)" \
	|| fail "P5 TCXc peak $tPeak °C (expected ≥ idle $tIdle + 10 and ≤ 95)"
fcmp "$pPeak" ">=" 80 && fcmp "$pPeak" "<=" 175 \
	&& pass "P5 PCPT rose to $pPeak W (in [80, 175]; the 7900X3D's PPT is 162 W)" \
	|| fail "P5 PCPT peak $pPeak W (expected [80, 175])"
sleep 20
tRec=$(pair TCXc); pRec=$(pair PCPT)
info "P5 20 s after the load: TCXc $tRec °C, PCPT $pRec W"
fcmp "$tRec" "<=" "$(awk -v a="$tPeak" 'BEGIN{print a-8}')" && fcmp "$pRec" "<=" "$(awk -v a="$pPeak" 'BEGIN{print a/2}')" \
	&& pass "P5 values fell back (TCXc ≥ 8 °C below peak, PCPT ≤ half of peak)" \
	|| fail "P5 values didn't fall back: TCXc $tRec (peak $tPeak), PCPT $pRec (peak $pPeak)"
fi

# --- Log lines from the kext ----------------------------------------------------------------------------------------
info "kext log lines this boot:"
log show --last boot --style compact --predicate 'eventMessage CONTAINS "RyzentoshCPU"' 2>/dev/null | grep "RyzentoshCPU: " | sed 's/^/      /' | head -20

info "not covered here: P6 (no CPU time without readers; by design), P7 sleep/wake (N/A for 0.1: the firmware framebuffer blocks system sleep), P2b (post-0.1)"
echo "summary: $FAILS failed"
[ "$FAILS" = 0 ]
