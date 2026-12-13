#!/bin/sh
# SPDX-License-Identifier: MIT
# CI entry point (GitHub macOS runner): host tests, the kext build with -Werror, the static analyzer, and the bench
# check tools (tools/pcheck/, built for x86_64; the bench runs them).
# The KDK symbol check and the OpenCore link check need the pinned KDK / boot KC and run on the bench.
set -eu
make test
make kext
# The HV PlugIn's test builds (ADR-0004 §9 T1, T16), each into build/<name>/ with its variant suffix. The Dell has no
# macOS SDK, so this runs on the macOS runner (and the bench) only.
make hv-publish hv-t16a-shape hv-t16b-bounds hv-t16c-guard
make analyze
make pcheck
bash -n tools/pcheck/p-checks.sh
bash -n tools/pcheck/b0-measure.sh
