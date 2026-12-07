#!/bin/sh
# SPDX-License-Identifier: MIT
# CI entry point (GitHub macOS runner): host tests, the kext build with -Werror, and the static analyzer.
# The KDK symbol check and the OpenCore link check need the pinned KDK / boot KC and run on the bench.
set -eu
make test
make kext
make analyze
