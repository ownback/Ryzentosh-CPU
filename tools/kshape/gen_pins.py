#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 ownback and the Ryzentosh contributors.
"""Derive the build check's shape pins and PM layout facts from the 25G241 KDK kernel.

ADR-0002 §5.3 steps 1 and 5 (and H3): for pmKextRegister, pmCPUControl, setPop, pmGetLogicalCPU and pmInitComplete,
the function's DWARF extent, the offsets of its RIP-relative disp32s and of the rel32s of its direct branches to
outside the function, and the SHA-256 of its bytes with those masked; the pmDispatch_t, pmCallBacks_t, x86_lcpu and
cpu_data layout numbers from the DWARF; the per-CPU displacements setPop and pmGetLogicalCPU use; the LC_UUID.

The output header holds offsets, lengths, digests, layout numbers and names only, never code bytes or listings
(licensing rule 7). Disassembly stays in memory. Any surprise exits non-zero.

    python3 -I tools/kshape/gen_pins.py --kernel K --dwarf K.dSYM/Contents/Resources/DWARF/kernel --out H
"""

import argparse
import concurrent.futures
import hashlib
import os
import re
import struct
import subprocess
import sys

# (C name, DWARF name, symtab name or None). The symtab address is checked for the two exported functions.
FUNCTIONS = [
    ("PmKextRegister", "pmKextRegister", "_pmKextRegister"),
    ("PmCPUControl", "pmCPUControl", "_pmCPUControl"),
    ("SetPop", "setPop", None),
    ("PmGetLogicalCPU", "pmGetLogicalCPU", None),
    ("PmInitComplete", "pmInitComplete", None),
]
DATA_SYMBOLS = ["_pmDispatch", "_pmInitDone"]

# The DWARF types of the fields B1 calls or reads; PmLayout.h declares these signatures.
TYPED_FIELDS = {
    "pmDispatch_t": {
        "MachineIdle": "uint64_t (*)(uint64_t)",
        "setMaxBusDelay": "void (*)(uint64_t)",
        "getMaxBusDelay": "uint64_t (*)()",
        "setMaxIntDelay": "void (*)(uint64_t)",
        "getMaxIntDelay": "uint64_t (*)()",
    },
    "pmCallBacks_t": {
        "setRTCPop": "uint64_t (*)(uint64_t)",
        "initComplete": "void (*)()",
        "GetLCPU": "x86_lcpu_t *(*)(int)",
        "GetMyLCPU": "x86_lcpu_t *(*)()",
    },
    "x86_lcpu_t": {"cpu_num": "uint32_t", "rtcPop": "uint64_t", "rtcDeadline": "uint64_t"},
    "cpu_data_t": {"lcpu": "x86_lcpu"},
}
LCPU_FIELDS = [("CpuNum", "cpu_num"), ("State", "state"), ("RtcPop", "rtcPop"), ("RtcDeadline", "rtcDeadline"),
               ("PmState", "pmState")]
# The callback slots whose functions B1 pins, and the function pmKextRegister must store in each.
SLOT_FUNCTIONS = [("setRTCPop", "setPop"), ("initComplete", "pmInitComplete"), ("GetLCPU", "pmGetLogicalCPU")]

PREFIX_MNEMONICS = {"lock", "rep", "repe", "repne", "repz", "repnz", "notrack", "bnd", "data16", "addr32", "cs",
                    "ds", "es", "fs", "gs", "ss", "rex64"}
U64 = (1 << 64) - 1


class GenError(Exception):
    pass


def fail(msg):
    raise GenError(msg)


def run(argv):
    env = dict(os.environ, LC_ALL="C")
    try:
        p = subprocess.run(argv, stdout=subprocess.PIPE, stderr=subprocess.PIPE, env=env, check=False)
    except OSError as e:
        fail("cannot run %s: %s" % (argv[0], e))
    if p.returncode != 0:
        fail("%s exited %d: %s" % (" ".join(argv[:2]), p.returncode, p.stderr.decode("utf-8", "replace").strip()))
    return p.stdout.decode("utf-8", "strict")


# --- Mach-O --------------------------------------------------------------------------------------------------------

LC_SEGMENT_64, LC_UUID = 0x19, 0x1B


def read_macho(path):
    with open(path, "rb") as f:
        data = f.read()
    if len(data) < 32:
        fail("kernel: too short for a Mach-O header")
    magic, cputype, _sub, filetype, ncmds, sizeofcmds, _flags, _res = struct.unpack_from("<IiiIIIII", data, 0)
    if magic != 0xFEEDFACF or cputype != 0x01000007 or filetype != 2:
        fail("kernel: not an x86_64 MH_EXECUTE Mach-O (magic %#x, cputype %#x, filetype %d)" %
             (magic, cputype & 0xFFFFFFFF, filetype))
    if 32 + sizeofcmds > len(data):
        fail("kernel: load commands run past the file")
    sections, segments, uuid = [], {}, None
    off = 32
    for _ in range(ncmds):
        cmd, cmdsize = struct.unpack_from("<II", data, off)
        if cmdsize < 8 or off + cmdsize > 32 + sizeofcmds:
            fail("kernel: bad load command size at %#x" % off)
        if cmd == LC_SEGMENT_64:
            segname, vmaddr, vmsize, _fo, _fs, _mp, _ip, nsects, _fl = struct.unpack_from("<16sQQQQiiII", data, off + 8)
            seg = segname.rstrip(b"\0").decode()
            if seg in segments:
                fail("kernel: segment %s twice" % seg)
            segments[seg] = (vmaddr, vmsize)
            if 72 + 80 * nsects > cmdsize:
                fail("kernel: segment %s sections run past its command" % seg)
            for i in range(nsects):
                so = off + 72 + 80 * i
                sectname, segn, addr, size, offset, _al, _ro, _nr, flags = struct.unpack_from("<16s16sQQIIIII", data, so)
                sections.append({"sect": sectname.rstrip(b"\0").decode(), "seg": segn.rstrip(b"\0").decode(),
                                 "addr": addr, "size": size, "offset": offset, "flags": flags})
        elif cmd == LC_UUID:
            if uuid is not None or cmdsize < 24:
                fail("kernel: bad or repeated LC_UUID")
            u = data[off + 8:off + 24].hex().upper()
            uuid = "%s-%s-%s-%s-%s" % (u[0:8], u[8:12], u[12:16], u[16:20], u[20:32])
        off += cmdsize
    if uuid is None:
        fail("kernel: no LC_UUID")
    if "__TEXT" not in segments:
        fail("kernel: no __TEXT segment")
    return {"data": data, "sections": sections, "segments": segments, "uuid": uuid}


def section(macho, seg, sect):
    found = [s for s in macho["sections"] if s["seg"] == seg and s["sect"] == sect]
    if len(found) != 1:
        fail("kernel: %d sections named %s,%s" % (len(found), seg, sect))
    return found[0]


def file_bytes(macho, lo, hi):
    for s in macho["sections"]:
        if s["addr"] <= lo and hi <= s["addr"] + s["size"]:
            if (s["flags"] & 0xFF) in (0x1, 0xC, 0x12):   # S_ZEROFILL, S_GB_ZEROFILL, S_THREAD_LOCAL_ZEROFILL
                fail("kernel: [%#x, %#x) lies in a zero-fill section" % (lo, hi))
            start = s["offset"] + (lo - s["addr"])
            return macho["data"][start:start + (hi - lo)]
    fail("kernel: no section holds [%#x, %#x)" % (lo, hi))


# --- Symbol table --------------------------------------------------------------------------------------------------

def symtab(nm, kernel, names):
    want = set(names)
    found = {}
    for line in run([nm, "--defined-only", kernel]).splitlines():
        parts = line.split()
        if len(parts) == 3 and parts[2] in want:
            if parts[2] in found:
                fail("nm: %s defined twice" % parts[2])
            found[parts[2]] = int(parts[0], 16)
    missing = sorted(want - set(found))
    if missing:
        fail("nm: not in the symbol table: %s" % ", ".join(missing))
    return found


# --- DWARF ---------------------------------------------------------------------------------------------------------

DIE_HEAD = re.compile(r"^0x([0-9a-f]+):(\s+)(DW_TAG_\w+)")
DIE_ATTR = re.compile(r"^\s+(DW_AT_\w+)\s+\((.*)\)\s*$")


def parse_dies(text):
    """[(indent after the offset = depth, offset, tag, {attr: raw value})] in output order."""
    dies = []
    for line in text.splitlines():
        m = DIE_HEAD.match(line)
        if m:
            dies.append((len(m.group(2)), int(m.group(1), 16), m.group(3), {}))
            continue
        m = DIE_ATTR.match(line)
        if m and dies:
            attrs = dies[-1][3]
            if m.group(1) in attrs:
                fail("dwarfdump: %s twice in DIE %#x" % (m.group(1), dies[-1][1]))
            attrs[m.group(1)] = m.group(2)
    return dies


def quoted(value):
    """The quoted name in an attribute value such as `0x0068859e "pmCPUControl"` or `("setPop")`."""
    m = re.search(r'"([^"]*)"\s*$', value)
    return m.group(1) if m else None


def hexval(value):
    m = re.fullmatch(r"0x([0-9a-f]+)", value.strip())
    if not m:
        fail("dwarfdump: not a plain hex value: %r" % value)
    return int(m.group(1), 16)


def die_ref(value):
    m = re.match(r"0x([0-9a-f]+)\b", value.strip())
    if not m:
        fail("dwarfdump: not a DIE reference: %r" % value)
    return int(m.group(1), 16)


def dwarf_extent(dwarfdump, dwarf, name):
    """[low_pc, high_pc) of the one concrete DW_TAG_subprogram named `name` (directly or via its origin)."""
    concrete = []
    for _depth, off, tag, attrs in parse_dies(run([dwarfdump, "--name=" + name, dwarf])):
        if tag != "DW_TAG_subprogram" or "DW_AT_low_pc" not in attrs or "DW_AT_high_pc" not in attrs:
            continue
        named = None
        for key in ("DW_AT_name", "DW_AT_abstract_origin", "DW_AT_specification"):
            if key in attrs:
                named = quoted(attrs[key])
                break
        if named == name:
            concrete.append((off, hexval(attrs["DW_AT_low_pc"]), hexval(attrs["DW_AT_high_pc"])))
    if len(concrete) != 1:
        fail("dwarf: %d concrete subprograms for %s (want exactly 1)" % (len(concrete), name))
    _off, lo, hi = concrete[0]
    if not (lo < hi and hi - lo <= 4096):
        fail("dwarf: %s has an unusable extent [%#x, %#x)" % (name, lo, hi))
    return lo, hi


def dwarf_struct(dwarfdump, dwarf, offset, seen=0):
    """(byte_size, [(name, offset, type)]) of the structure at offset, through typedefs."""
    if seen > 4:
        fail("dwarf: typedef chain too long at %#x" % offset)
    dies = parse_dies(run([dwarfdump, "--debug-info=%#x" % offset, "--show-children", "--recurse-depth=1", dwarf]))
    if not dies or dies[0][1] != offset:
        fail("dwarf: no DIE at %#x" % offset)
    depth0, _off, tag, attrs = dies[0]
    if tag == "DW_TAG_typedef":
        return dwarf_struct(dwarfdump, dwarf, die_ref(attrs["DW_AT_type"]), seen + 1)
    if tag != "DW_TAG_structure_type" or "DW_AT_byte_size" not in attrs:
        fail("dwarf: DIE %#x is %s, not a sized structure" % (offset, tag))
    members = []
    child_depth = None
    for depth, off, ctag, cattrs in dies[1:]:
        if depth <= depth0:
            break
        if child_depth is None:
            child_depth = depth
        if depth != child_depth or ctag != "DW_TAG_member":
            continue
        name = quoted(cattrs.get("DW_AT_name", "")) or ""
        loc = cattrs.get("DW_AT_data_member_location")
        if loc is None:
            fail("dwarf: member %r of %#x has no location" % (name, offset))
        m = re.fullmatch(r"(?:DW_OP_plus_uconst\s+)?0x([0-9a-f]+)", loc.strip())
        if not m:
            fail("dwarf: member %r of %#x has an unsupported location %r" % (name, offset, loc))
        members.append((name, int(m.group(1), 16), quoted(cattrs.get("DW_AT_type", "")) or ""))
    return hexval(attrs["DW_AT_byte_size"]), members


def dwarf_typedef(dwarfdump, dwarf, name):
    """The layout of typedef `name`; every copy in the DWARF must agree."""
    targets = sorted({die_ref(attrs["DW_AT_type"])
                      for _d, _o, tag, attrs in parse_dies(run([dwarfdump, "--name=" + name, dwarf]))
                      if tag == "DW_TAG_typedef" and quoted(attrs.get("DW_AT_name", "")) == name
                      and "DW_AT_type" in attrs})
    if not targets:
        fail("dwarf: no typedef %s" % name)
    first = None
    with concurrent.futures.ThreadPoolExecutor(max_workers=8) as pool:
        results = list(pool.map(lambda t: dwarf_struct(dwarfdump, dwarf, t), targets))
    for t, (size, members) in zip(targets, results):
        layout = (size, tuple(members))
        if first is None:
            first = layout
        elif layout != first:
            fail("dwarf: the copies of %s disagree (%#x)" % (name, t))
    size, members = first
    byname = {}
    for mname, moff, mtype in members:
        if mname:
            if mname in byname:
                fail("dwarf: %s has two members named %s" % (name, mname))
            byname[mname] = (moff, mtype)
    for field, want in TYPED_FIELDS.get(name, {}).items():
        if field not in byname:
            fail("dwarf: %s has no member %s" % (name, field))
        if byname[field][1] != want:
            fail("dwarf: %s.%s is %r, expected %r" % (name, field, byname[field][1], want))
    return {"size": size, "members": list(members), "byname": byname, "copies": len(targets)}


def pointer_table(layout, name):
    members = layout["members"]
    if layout["size"] != 8 * len(members):
        fail("dwarf: %s is %#x bytes for %d members, not a table of pointers" % (name, layout["size"], len(members)))
    for i, (mname, moff, _t) in enumerate(members):
        if not mname or moff != 8 * i:
            fail("dwarf: %s member %d (%r) is at %#x, not %#x" % (name, i, mname, moff, 8 * i))
    return members


# --- Disassembly ---------------------------------------------------------------------------------------------------

LABEL = re.compile(r"^[0-9a-f]+ <[^>]*>:$")
COMMENT_TARGET = re.compile(r"^0x([0-9a-f]+)(?:\s+<([^>]+)>)?$")
RIP_OPERAND = re.compile(r"(-?0x[0-9a-f]+)?\(%rip\)")
BARE_TARGET = re.compile(r"^0x([0-9a-f]+)(?:\s+<[^>]*>)?$")


def disassemble(objdump, kernel, lo, hi, name):
    out = run([objdump, "-d", "-z", "--print-imm-hex", "--start-address=%#x" % lo, "--stop-address=%#x" % hi,
               kernel])
    insns = []
    for line in out.splitlines():
        if (not line.strip() or line.endswith("file format mach-o 64-bit x86-64")
                or line.startswith("Disassembly of section") or LABEL.match(line)):
            continue
        m = re.match(r"^\s*([0-9a-f]+):(.*)$", line)
        if not m:
            fail("%s: unparsable objdump line %r" % (name, line))
        fields = m.group(2).split("\t", 2)
        if len(fields) < 2:
            fail("%s: unparsable objdump line %r" % (name, line))
        raw = fields[0].split()
        if not raw or any(not re.fullmatch(r"[0-9a-f]{2}", b) for b in raw):
            fail("%s: unparsable raw bytes in %r" % (name, line))
        mnem = fields[1].strip()
        if not re.fullmatch(r"[a-z][a-z0-9]*", mnem):
            fail("%s: unparsable mnemonic in %r" % (name, line))
        if mnem in PREFIX_MNEMONICS:
            fail("%s: unsupported prefix line %r" % (name, line))
        rest = fields[2] if len(fields) == 3 else ""
        ops, _, comment = rest.partition("##")
        ops, comment = ops.strip(), comment.strip()
        cm = COMMENT_TARGET.match(comment) if comment else None
        insns.append({"addr": int(m.group(1), 16), "bytes": bytes(int(b, 16) for b in raw), "mnem": mnem,
                      "ops": ops, "caddr": int(cm.group(1), 16) if cm else None,
                      "csym": cm.group(2) if cm else None})
    # The instructions tile [lo, hi) exactly.
    at = lo
    for i in insns:
        if i["addr"] != at:
            fail("%s: instruction at %#x, expected %#x (gap or overlap)" % (name, i["addr"], at))
        at += len(i["bytes"])
        i["end"] = at
    if not insns or at != hi:
        fail("%s: instructions end at %#x, the DWARF extent at %#x" % (name, at, hi))
    return insns


def s32(v):
    v &= 0xFFFFFFFF
    return v - (1 << 32) if v & 0x80000000 else v


def derive_masks(name, lo, hi, insns):
    starts = {i["addr"] for i in insns}
    masks = []
    for i in insns:
        b, end, ops = i["bytes"], i["end"], i["ops"]
        rips = RIP_OPERAND.findall(ops)
        if len(rips) > 1:
            fail("%s: %#x has %d RIP operands" % (name, i["addr"], len(rips)))
        if rips:
            disp = int(rips[0], 16) if rips[0] else 0
            if not -(1 << 31) <= disp < (1 << 31):
                fail("%s: %#x RIP displacement %#x is not a disp32" % (name, i["addr"], disp))
            pat = struct.pack("<i", disp)
            hits = [k for k in range(len(b) - 3) if b[k:k + 4] == pat]
            if len(hits) != 1 or hits[0] < 1:
                fail("%s: %#x RIP disp found %d times (at %s)" % (name, i["addr"], len(hits), hits))
            target = (end + disp) & U64
            if i["caddr"] is None or i["caddr"] != target:
                fail("%s: %#x RIP target %#x doesn't match objdump's comment %s" %
                     (name, i["addr"], target, i["caddr"]))
            masks.append({"offset": i["addr"] + hits[0] - lo, "nextIp": end - lo, "kind": "RipDisp32",
                          "target": target, "sym": i["csym"], "insn": i})
            continue
        direct = BARE_TARGET.match(ops)
        if not direct:
            continue
        mnem = i["mnem"]
        if not (mnem in ("call", "callq", "jmp", "jmpq") or re.fullmatch(r"j[a-z]+", mnem)):
            fail("%s: %#x %s has a direct target but isn't a known branch" % (name, i["addr"], mnem))
        target = int(direct.group(1), 16)
        if lo <= target < hi:
            if target not in starts:
                fail("%s: %#x branches into the middle of an instruction (%#x)" % (name, i["addr"], target))
            continue   # internal: compared exactly
        rel = target - end
        rel32_form = len(b) >= 5 and (b[-5] in (0xE8, 0xE9) or (len(b) >= 6 and b[-6] == 0x0F and 0x80 <= b[-5] <= 0x8F))
        if rel32_form and -(1 << 31) <= rel < (1 << 31) and s32(struct.unpack("<I", b[-4:])[0]) == rel:
            masks.append({"offset": end - 4 - lo, "nextIp": end - lo, "kind": "ExternalRel32", "target": target,
                          "sym": i["csym"] or direct.group(0).partition("<")[2].rstrip(">") or None, "insn": i})
            continue
        if len(b) >= 2 and -128 <= rel < 128 and (b[-1] - 256 if b[-1] & 0x80 else b[-1]) == rel:
            fail("%s: %#x is an external rel8 branch to %#x" % (name, i["addr"], target))
        fail("%s: %#x external branch to %#x has no recognisable rel32" % (name, i["addr"], target))
    # Sorted, non-overlapping, inside the function (what pinWellFormed checks).
    prev_end = 0
    for k, m in enumerate(masks):
        if (k and m["offset"] < prev_end) or m["offset"] + 4 > m["nextIp"] or m["nextIp"] > hi - lo:
            fail("%s: malformed mask %r" % (name, {x: m[x] for x in ("offset", "nextIp", "kind")}))
        prev_end = m["offset"] + 4
    return masks


def masked_digest(code, masks):
    buf = bytearray(code)
    for m in masks:
        buf[m["offset"]:m["offset"] + 4] = b"\0\0\0\0"
    return hashlib.sha256(bytes(buf)).digest()


def mask_target_from_bytes(lo, code, m):
    disp = s32(struct.unpack_from("<I", code, m["offset"])[0])
    return (lo + m["nextIp"] + disp) & U64


# --- Cross-checks --------------------------------------------------------------------------------------------------

def in_section(sect, addr, size, align):
    return addr % align == 0 and sect["addr"] <= addr and addr - sect["addr"] <= sect["size"] - size


def cross_checks(fn, syms, macho, layouts, log):
    common = section(macho, "__DATA", "__common")
    pmd, done = syms["_pmDispatch"], syms["_pmInitDone"]

    # 1. pmCPUControl: one mask, a RipDisp32 naming _pmDispatch, resolving to it from the bytes.
    f = fn["pmCPUControl"]
    ms = f["masks"]
    if len(ms) != 1 or ms[0]["kind"] != "RipDisp32" or ms[0]["sym"] != "_pmDispatch":
        fail("check 1: pmCPUControl must have exactly one RipDisp32 mask, to _pmDispatch")
    if mask_target_from_bytes(f["lo"], f["code"], ms[0]) != pmd:
        fail("check 1: pmCPUControl's RIP target isn't _pmDispatch")
    log("check 1 ok: pmCPUControl has one RipDisp32 mask {%d, %d}, to _pmDispatch %#x" %
        (ms[0]["offset"], ms[0]["nextIp"], pmd))

    # 2. _pmDispatch is 8-aligned inside __DATA,__common (and _pmInitDone 4-aligned).
    if not in_section(common, pmd, 8, 8):
        fail("check 2: _pmDispatch %#x isn't an aligned u64 inside __DATA,__common" % pmd)
    if not in_section(common, done, 4, 4):
        fail("check 2: _pmInitDone %#x isn't an aligned u32 inside __DATA,__common" % done)
    log("check 2 ok: _pmDispatch %#x and _pmInitDone %#x inside __DATA,__common [%#x, +%#x)" %
        (pmd, done, common["addr"], common["size"]))

    # 3. pmInitComplete: its first instruction's RIP mask -> _pmDispatch, its last RIP mask -> _pmInitDone (movl $0x1).
    f = fn["pmInitComplete"]
    rips = [m for m in f["masks"] if m["kind"] == "RipDisp32"]
    if not rips or rips[0]["insn"]["addr"] != f["lo"]:
        fail("check 3: pmInitComplete's first instruction isn't RIP-relative")
    if mask_target_from_bytes(f["lo"], f["code"], rips[0]) != pmd:
        fail("check 3: pmInitComplete's first RIP mask isn't _pmDispatch")
    last = rips[-1]
    if mask_target_from_bytes(f["lo"], f["code"], last) != done:
        fail("check 3: pmInitComplete's last RIP mask isn't _pmInitDone")
    if last["insn"]["mnem"] != "movl" or not last["insn"]["ops"].startswith("$0x1, "):
        fail("check 3: pmInitComplete's last RIP instruction isn't a store of 1")
    f["dispatchMask"] = f["masks"].index(rips[0])
    f["initDoneMask"] = f["masks"].index(last)
    if f["initDoneMask"] != len(f["masks"]) - 1:
        fail("check 3: pmInitComplete's initDone mask isn't its last mask")
    log("check 3 ok: pmInitComplete mask %d -> _pmDispatch, mask %d -> _pmInitDone %#x" %
        (f["dispatchMask"], f["initDoneMask"], done))

    # 4. pmKextRegister's RIP masks resolve to setPop, pmGetLogicalCPU and pmInitComplete, each stored by the next
    #    instruction into its pmCallBacks_t slot; and the version compare.
    f = fn["pmKextRegister"]
    cb = layouts["pmCallBacks_t"]["byname"]
    insns = f["insns"]
    for slot, callee in SLOT_FUNCTIONS:
        hits = [m for m in f["masks"]
                if m["kind"] == "RipDisp32" and mask_target_from_bytes(f["lo"], f["code"], m) == fn[callee]["lo"]]
        if len(hits) != 1:
            fail("check 4: %d RIP masks of pmKextRegister resolve to %s (want 1)" % (len(hits), callee))
        lea = hits[0]["insn"]
        lm = re.fullmatch(r"-?0x[0-9a-f]+\(%rip\), (%r\w+)", lea["ops"])
        if lea["mnem"] != "leaq" or not lm:
            fail("check 4: the reference to %s isn't a leaq into a register" % callee)
        nxt = insns[insns.index(lea) + 1]
        sm = re.fullmatch(r"(%r\w+), (?:(0x[0-9a-f]+))?\(%rdx\)", nxt["ops"])
        if nxt["mnem"] != "movq" or not sm or sm.group(1) != lm.group(1):
            fail("check 4: %s's address isn't stored straight into the callbacks (%%rdx)" % callee)
        stored = int(sm.group(2), 16) if sm.group(2) else 0
        if stored != cb[slot][0]:
            fail("check 4: %s is stored at +%#x, pmCallBacks_t.%s is at +%#x" % (callee, stored, slot, cb[slot][0]))
        log("check 4 ok: pmKextRegister stores %s (%#x, from the bytes) into callbacks +%#x (%s)" %
            (callee, fn[callee]["lo"], stored, slot))
    vers = [i for i in insns if i["mnem"] == "cmpl" and re.fullmatch(r"\$0x[0-9a-f]+, %edi", i["ops"])]
    if len(vers) != 1:
        fail("check 4: %d version compares of %%edi in pmKextRegister (want 1)" % len(vers))
    version = int(vers[0]["ops"].split(",")[0][1:], 16)
    log("check 4 ok: pmKextRegister compares the version with %d" % version)

    # 5. setPop: one %gs:0x0 load; exactly one store each to lcpu+rtcPop and lcpu+rtcDeadline off that register, and
    #    no other store through it. pmGetLogicalCPU: exactly one non-RIP leaq disp(%reg).
    f = fn["setPop"]
    gs = [re.fullmatch(r"%gs:0x0, (%r\w+)", i["ops"]) for i in f["insns"] if i["mnem"] == "movq"]
    gs = [g for g in gs if g]
    if len(gs) != 1:
        fail("check 5: %d %%gs:0x0 loads in setPop (want 1)" % len(gs))
    reg = gs[0].group(1)
    stores = []
    for i in f["insns"]:
        sm = re.fullmatch(r"%\w+, (0x[0-9a-f]+)\(" + re.escape(reg) + r"\)", i["ops"])
        if i["mnem"].startswith("mov") and sm:
            stores.append(int(sm.group(1), 16))
    lcpu = layouts["cpu_data_t"]["byname"]["lcpu"][0]
    lb = layouts["x86_lcpu_t"]["byname"]
    want_pop, want_deadline = lcpu + lb["rtcPop"][0], lcpu + lb["rtcDeadline"][0]
    if len(stores) != 2 or stores.count(want_pop) != 1 or stores.count(want_deadline) != 1:
        fail("check 5: setPop's stores off %s are %s, want one each at %#x and %#x" %
             (reg, [hex(s) for s in stores], want_pop, want_deadline))
    pop_disp = stores[stores.index(want_pop)]
    deadline_disp = stores[stores.index(want_deadline)]
    f = fn["pmGetLogicalCPU"]
    leas = [re.fullmatch(r"(0x[0-9a-f]+)\(%r(?!ip\))\w+\), %r\w+", i["ops"]) for i in f["insns"] if i["mnem"] == "leaq"]
    leas = [m for m in leas if m]
    if len(leas) != 1:
        fail("check 5: %d non-RIP leaq disp(%%reg) in pmGetLogicalCPU (want 1)" % len(leas))
    lcpu_disp = int(leas[0].group(1), 16)
    if sum(1 for i in f["insns"] if i["mnem"] == "cmoveq") != 1:
        fail("check 5: pmGetLogicalCPU has no single cmoveq (the NULL case)")
    log("check 5 ok: setPop stores rtcPop at %#x and rtcDeadline at %#x off %%gs:0; pmGetLogicalCPU adds %#x" %
        (pop_disp, deadline_disp, lcpu_disp))
    return {"version": version, "popDisp": pop_disp, "deadlineDisp": deadline_disp, "lcpuDisp": lcpu_disp}


# --- Output --------------------------------------------------------------------------------------------------------

def upper_first(s):
    return s[:1].upper() + s[1:]


def emit(fn, layouts, facts, uuid):
    o = []
    w = o.append
    w("// SPDX-License-Identifier: MIT")
    w("// Copyright (c) 2026 ownback and the Ryzentosh contributors.")
    w("//")
    w("// generated by tools/kshape/gen_pins.py from the 25G241 KDK kernel; offsets, lengths, SHA-256 digests and layout")
    w("// numbers only, no Apple code bytes. Don't edit: `make pins` regenerates it, `make shapes-check` compares.")
    w("//")
    w("// Facts (docs/LLMs/decisions/ADR-0002-cstates-pmkextregister.md §3.1, §3.2, §5.3 steps 1 and 5, §8 H3), from the")
    w("// kernel with LC_UUID %s and its DWARF:" % uuid)
    w("//  - each pin covers the function's DWARF extent; its masks are its RIP-relative disp32s and the rel32s of its")
    w("//    direct branches to outside it (KernelShape.h);")
    w("//  - the pmDispatch_t, pmCallBacks_t, x86_lcpu_t and cpu_data_t numbers are DWARF struct sizes and member offsets;")
    w("//  - kSetPop*Disp, kGetLcpuDisp and kPinnedPmDispatchVersion are read from the pinned functions' instructions.")
    w("")
    w("#pragma once")
    w("")
    w("#include <stdint.h>")
    w("")
    w('#include "KernelShape.h"')
    w("")
    w("namespace RyzentoshCPUModel {")
    w("")
    w('inline constexpr char kPinnedKernelUuid[] = "%s";' % uuid)
    w("")
    w("// Shape pins (ADR-0002 §5.3 steps 1 and 5).")
    for cname, dname, _sym in FUNCTIONS:
        f = fn[dname]
        w("inline constexpr ShapeMask kMasks%s[] = {" % cname)
        for m in f["masks"]:
            sym = m["sym"] if m["sym"] and re.fullmatch(r"[A-Za-z_][A-Za-z0-9_.]*", m["sym"]) else None
            w("\t{0x%04x, 0x%04x, ShapeMaskKind::%s},%s" %
              (m["offset"], m["nextIp"], m["kind"], ("   // " + sym) if sym else ""))
        w("};")
        d = f["digest"]
        w('inline constexpr ShapePin kPin%s = {"%s", %d, kMasks%s, %d,' % (cname, dname, f["hi"] - f["lo"], cname,
                                                                          len(f["masks"])))
        w("\t{" + ", ".join("0x%02x" % x for x in d[:16]) + ",")
        w("\t " + ", ".join("0x%02x" % x for x in d[16:]) + "}};")
        w('static_assert(pinWellFormed(kPin%s), "pin %s is well formed");' % (cname, dname))
        w("")
    w("inline constexpr uint32_t kPmCPUControlDispatchMask = %d;     // -> _pmDispatch" % 0)
    w("inline constexpr uint32_t kPmInitCompleteDispatchMask = %d;   // -> _pmDispatch" % fn["pmInitComplete"]["dispatchMask"])
    w("inline constexpr uint32_t kPmInitCompleteInitDoneMask = %d;   // -> _pmInitDone" % fn["pmInitComplete"]["initDoneMask"])
    w("")
    w("// Read from the pinned instructions.")
    w("inline constexpr uint32_t kPinnedPmDispatchVersion = %d;   // pmKextRegister's version compare" % facts["version"])
    w("inline constexpr uint32_t kSetPopRtcPopDisp = 0x%x;        // setPop's rtcPop store off %%gs:0" % facts["popDisp"])
    w("inline constexpr uint32_t kSetPopRtcDeadlineDisp = 0x%x;   // setPop's rtcDeadline store off %%gs:0" %
      facts["deadlineDisp"])
    w("inline constexpr uint32_t kGetLcpuDisp = 0x%x;             // pmGetLogicalCPU: per-CPU data + this" %
      facts["lcpuDisp"])
    w("")
    for tname, prefix in (("pmDispatch_t", "Dispatch"), ("pmCallBacks_t", "Callbacks")):
        lay = layouts[tname]
        w("// %s (DWARF): %d pointers." % (tname, len(lay["members"])))
        w("inline constexpr uint32_t k%sSize = 0x%x;" % (prefix, lay["size"]))
        w("inline constexpr uint32_t k%sFieldCount = %d;" % (prefix, len(lay["members"])))
        for mname, moff, _t in lay["members"]:
            w("inline constexpr uint32_t k%s%s = 0x%02x;" % (prefix, upper_first(mname), moff))
        w("")
    lb = layouts["x86_lcpu_t"]
    w("// x86_lcpu_t and cpu_data_t (DWARF).")
    w("inline constexpr uint32_t kLcpuSize = 0x%x;" % lb["size"])
    for cn, dn in LCPU_FIELDS:
        w("inline constexpr uint32_t kLcpu%s = 0x%02x;" % (cn, lb["byname"][dn][0]))
    w("inline constexpr uint32_t kCpuDataLcpu = 0x%x;" % layouts["cpu_data_t"]["byname"]["lcpu"][0])
    w("")
    w("} // namespace RyzentoshCPUModel")
    return "\n".join(o) + "\n"


def main(argv):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--kernel", required=True)
    ap.add_argument("--dwarf", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--objdump", default="llvm-objdump")
    ap.add_argument("--dwarfdump", default="llvm-dwarfdump")
    ap.add_argument("--nm", default="llvm-nm")
    ap.add_argument("-q", "--quiet", action="store_true")
    a = ap.parse_args(argv)
    log = (lambda s: None) if a.quiet else (lambda s: print("gen_pins: " + s, file=sys.stderr))

    try:
        macho = read_macho(a.kernel)
        syms = symtab(a.nm, a.kernel, [s for _c, _d, s in FUNCTIONS if s] + DATA_SYMBOLS)
        layouts = {}
        for tname in ("pmDispatch_t", "pmCallBacks_t", "x86_lcpu_t", "cpu_data_t"):
            layouts[tname] = dwarf_typedef(a.dwarfdump, a.dwarf, tname)
        pointer_table(layouts["pmDispatch_t"], "pmDispatch_t")
        pointer_table(layouts["pmCallBacks_t"], "pmCallBacks_t")
        for _cn, dn in LCPU_FIELDS:
            if dn not in layouts["x86_lcpu_t"]["byname"]:
                fail("dwarf: x86_lcpu_t has no member %s" % dn)
        log("layouts: pmDispatch_t %#x, pmCallBacks_t %#x, x86_lcpu_t %#x, cpu_data_t.lcpu %#x (%s copies agree)" %
            (layouts["pmDispatch_t"]["size"], layouts["pmCallBacks_t"]["size"], layouts["x86_lcpu_t"]["size"],
             layouts["cpu_data_t"]["byname"]["lcpu"][0],
             "/".join(str(layouts[t]["copies"]) for t in ("pmDispatch_t", "pmCallBacks_t", "x86_lcpu_t",
                                                          "cpu_data_t"))))

        fn = {}
        for _cname, dname, sym in FUNCTIONS:
            lo, hi = dwarf_extent(a.dwarfdump, a.dwarf, dname)
            if sym and syms[sym] != lo:
                fail("%s: symtab %#x != DWARF low_pc %#x" % (dname, syms[sym], lo))
            insns = disassemble(a.objdump, a.kernel, lo, hi, dname)
            code = b"".join(i["bytes"] for i in insns)
            if file_bytes(macho, lo, hi) != code:
                fail("%s: objdump's bytes differ from the file's" % dname)
            masks = derive_masks(dname, lo, hi, insns)
            fn[dname] = {"lo": lo, "hi": hi, "insns": insns, "code": code, "masks": masks,
                         "digest": masked_digest(code, masks)}
            log("%s: [%#x, %#x) %d bytes, masks %s, sha256 %s" %
                (dname, lo, hi, hi - lo,
                 " ".join("%d/%d/%s" % (m["offset"], m["nextIp"], m["kind"]) for m in masks) or "none",
                 fn[dname]["digest"].hex()))

        facts = cross_checks(fn, syms, macho, layouts, log)
        text = emit(fn, layouts, facts, macho["uuid"])
    except GenError as e:
        print("gen_pins: error: %s" % e, file=sys.stderr)
        return 1
    with open(a.out, "w", encoding="utf-8", newline="\n") as f:
        f.write(text)
    log("wrote %s (kernel UUID %s)" % (a.out, macho["uuid"]))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
