#!/bin/bash
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 ownback and the Ryzentosh contributors.
#
# b0-measure.sh: the macOS "before" numbers for track B (PHASE2-PLAN B0): package power and die temperature at idle,
# and under a vector FMA load (the PPT check, FINDINGS F-0001 item 3). Reads the RyzentoshCPU SMC keys PCPT (package
# power, W) and TCXc (Tctl, degC) through AppleSMC once a second. Read-only: no sudo, no kextload, no writes outside a
# temporary directory (it compiles smckey.c and vecload.c there and removes it).
#
# Usage (on the bench, from a checkout):
#   tools/pcheck/b0-measure.sh idle               30 s settle, then 120 s of samples. Don't touch the Mac meanwhile.
#   tools/pcheck/b0-measure.sh load [avx512|avx2]  10 s baseline, 60 s vecload on every logical CPU, 30 s recovery.
# Output: CSV lines "t,phase,pcpt_w,tcxc_c" and a summary per phase (mean / median / min / max).

set -u
HERE=$(cd "$(dirname "$0")" && pwd)
TMP=$(mktemp -d "${TMPDIR:-/tmp}/rcpu-b0.XXXXXX")
LOADPID=""
cleanup() {
	[ -n "$LOADPID" ] && kill "$LOADPID" 2>/dev/null
	rm -rf "$TMP"
}
trap cleanup EXIT INT TERM

MODE=${1:-}
ISA=${2:-avx512}
case "$MODE" in idle | load) ;; *) echo "usage: $0 idle | load [avx512|avx2]" >&2; exit 2 ;; esac
case "$ISA" in avx512 | avx2) ;; *) echo "usage: $0 idle | load [avx512|avx2]" >&2; exit 2 ;; esac

if ! cc -O1 -Wall -Wextra -o "$TMP/smckey" "$HERE/smckey.c" -framework IOKit -framework CoreFoundation 2>"$TMP/cc.log" ||
   ! cc -O2 -Wall -Wextra -o "$TMP/vecload" "$HERE/vecload.c" 2>>"$TMP/cc.log"; then
	cat "$TMP/cc.log" >&2
	exit 2
fi

# value KEY: the decoded value of one SMC key, or "na".
value() { "$TMP/smckey" "$1" 2>/dev/null | sed -n 's/.* value=\([-0-9.]*\).*/\1/p' | head -1 | grep . || echo na; }

T0=$(date +%s)
# sample PHASE SECONDS: one CSV line per second.
sample() {
	local phase=$1 n=$2 i
	for i in $(seq 1 "$n"); do
		echo "$(( $(date +%s) - T0 )),$phase,$(value PCPT),$(value TCXc)" | tee -a "$TMP/samples.csv"
		sleep 1
	done
}

echo "RyzentoshCPU B0 $MODE${MODE:+ }$([ "$MODE" = load ] && echo "$ISA") on $(sw_vers -productVersion) ($(sw_vers -buildVersion)), $(date -u +%Y-%m-%dT%H:%M:%SZ)"
echo "t,phase,pcpt_w,tcxc_c"
if [ "$MODE" = idle ]; then
	sleep 30
	sample idle 120
else
	sample base 10
	"$TMP/vecload" -i "$ISA" 60 > "$TMP/vecload.out" &
	LOADPID=$!
	sample load 60
	wait "$LOADPID"
	LOADPID=""
	sample recovery 30
	echo "vecload: $(cat "$TMP/vecload.out")"
fi

echo "summary (phase metric: mean median min max n)"
for phase in idle base load recovery; do
	for col in 3 4; do
		name=$([ $col = 3 ] && echo pcpt_w || echo tcxc_c)
		awk -F, -v p="$phase" -v c="$col" '$2 == p && $c != "na" { print $c }' "$TMP/samples.csv" | sort -n |
			awk -v p="$phase" -v m="$name" '{ v[NR] = $1; s += $1 }
				END { if (NR) printf "%s %s: %.1f %.1f %.1f %.1f %d\n", p, m, s / NR, (NR % 2 ? v[(NR + 1) / 2] : (v[NR / 2] + v[NR / 2 + 1]) / 2), v[1], v[NR], NR }'
	done
done
