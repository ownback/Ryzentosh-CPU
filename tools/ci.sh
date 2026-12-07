#!/bin/sh
# SPDX-License-Identifier: MIT
# CI entry point (GitHub macOS runner): host tests, the kext build with -Werror, the static analyzer, and the bench
# check tools (tools/pcheck/, built for x86_64; the bench runs them).
# The KDK symbol check and the OpenCore link check need the pinned KDK / boot KC and run on the bench.
set -eu
make test
make kext
make analyze
make pcheck
bash -n tools/pcheck/p-checks.sh
bash -n tools/pcheck/b0-measure.sh
