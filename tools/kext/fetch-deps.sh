#!/bin/sh
# SPDX-License-Identifier: MIT
# fetch-deps.sh <dir>: downloads the Lilu and VirtualSMC release builds the live EFI uses (pinned versions, sha256 from
# Ryzentosh-EFI docs/LLMs/KEXTS.md) and unpacks their binaries into <dir>. Only check_symbols.sh reads them: nothing
# from them is linked or shipped.
set -eu
DIR=${1:?usage: fetch-deps.sh <dir>}
mkdir -p "$DIR"
fetch() { # name version sha256
  zip="$DIR/$1-$2-RELEASE.zip"
  [ -f "$zip" ] || curl -fsSL -o "$zip" "https://github.com/acidanthera/$1/releases/download/$2/$1-$2-RELEASE.zip"
  echo "$3  $zip" | shasum -a 256 -c - >/dev/null || { echo "fetch-deps: $zip checksum mismatch"; rm -f "$zip"; exit 1; }
  rm -rf "$DIR/$1" && mkdir -p "$DIR/$1" && unzip -qo "$zip" -d "$DIR/$1"
}
fetch Lilu 1.7.2 53967d7dcfaab01023a33df2e969a89522f13d6654a6a56ac4711b62dabf3ab8
fetch VirtualSMC 1.3.8 2e29a8aaf91b4eb0bcdf5913ed17e70f5cf76531122acd4132eff7813a54de8b
