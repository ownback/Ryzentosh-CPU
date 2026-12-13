# SPDX-License-Identifier: MIT
# Copyright (c) 2026 ownback and the Ryzentosh contributors.
"""check_hv_plist.py <Info.plist> [--applehv <AppleHV Info.plist>]: the HV PlugIn's personality (ADR-0004 §3.1, §4.1).

Checks the bundle id, the one personality (IOClass RyzentoshCPUHV, IOMatchCategory "AppleHV", IOProviderClass
IOResources, IOResourceMatch "IOKit", IOProbeScore > 0, no IOUserClientClass) and OSBundleLibraries (exactly the KPIs
it imports, com.apple.kpi.private among them; no Lilu or VirtualSMC). With --applehv (the pinned KDK's AppleHV), also
that AppleHV's personality in the category has the same provider and match keys and no higher IOProbeScore, so ours
wins the category in the same matching pass. Reads only. Exit 0 when every check passes.
"""

import plistlib
import sys

BUNDLE_ID = "com.ryzentosh.cpu.hv"
CATEGORY = "AppleHV"
MATCH = {"IOProviderClass": "IOResources", "IOResourceMatch": "IOKit", "IOMatchCategory": CATEGORY}
LIBRARIES = {
    "com.apple.kpi.bsd",
    "com.apple.kpi.iokit",
    "com.apple.kpi.libkern",
    "com.apple.kpi.mach",
    "com.apple.kpi.private",
    "com.apple.kpi.unsupported",
}


def load(path):
    with open(path, "rb") as f:
        return plistlib.load(f)


def main(argv):
    if len(argv) not in (2, 4) or (len(argv) == 4 and argv[2] != "--applehv"):
        print("usage: check_hv_plist.py <Info.plist> [--applehv <AppleHV Info.plist>]")
        return 2
    errors = []
    info = load(argv[1])

    if info.get("CFBundleIdentifier") != BUNDLE_ID:
        errors.append(f"CFBundleIdentifier is {info.get('CFBundleIdentifier')!r}, want {BUNDLE_ID!r}")
    if info.get("CFBundleExecutable") != "RyzentoshCPUHV":
        errors.append(f"CFBundleExecutable is {info.get('CFBundleExecutable')!r}")

    personalities = info.get("IOKitPersonalities", {})
    if len(personalities) != 1:
        errors.append(f"{len(personalities)} personalities, want 1")
    ours = next(iter(personalities.values()), {})
    for key, want in list(MATCH.items()) + [("IOClass", "RyzentoshCPUHV"), ("CFBundleIdentifier", BUNDLE_ID)]:
        if ours.get(key) != want:
            errors.append(f"personality {key} is {ours.get(key)!r}, want {want!r}")
    score = ours.get("IOProbeScore")
    if not isinstance(score, int) or isinstance(score, bool) or score <= 0:
        errors.append(f"personality IOProbeScore is {score!r}, want an integer > 0")
    if "IOUserClientClass" in ours:
        errors.append("personality has IOUserClientClass (no user client, ADR-0004 §4.1)")

    libs = set(info.get("OSBundleLibraries", {}))
    if libs != LIBRARIES:
        errors.append(f"OSBundleLibraries: missing {sorted(LIBRARIES - libs)}, unexpected {sorted(libs - LIBRARIES)}")

    if len(argv) == 4:
        apple = [p for p in load(argv[3]).get("IOKitPersonalities", {}).values()
                 if p.get("IOMatchCategory") == CATEGORY]
        if len(apple) != 1:
            errors.append(f"AppleHV: {len(apple)} personalities in category {CATEGORY!r}, want 1")
        else:
            a = apple[0]
            for key in ("IOProviderClass", "IOResourceMatch"):
                if a.get(key) != ours.get(key):
                    errors.append(f"AppleHV {key} is {a.get(key)!r}, ours {ours.get(key)!r}")
            a_score = a.get("IOProbeScore", 0)
            if isinstance(score, int) and a_score >= score:
                errors.append(f"AppleHV IOProbeScore {a_score} is not below ours ({score})")
            print(f"hvplist: AppleHV {a.get('IOProviderClass')}/{a.get('IOResourceMatch')}, "
                  f"IOProbeScore {a.get('IOProbeScore', 'absent')}")

    if errors:
        for e in errors:
            print(f"hvplist: FAIL {argv[1]}: {e}")
        return 1
    print(f"hvplist: {argv[1]}: {BUNDLE_ID}, {ours.get('IOProviderClass')}/{ours.get('IOResourceMatch')}, "
          f"category {CATEGORY}, IOProbeScore {score}, libraries {', '.join(sorted(libs))}")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
