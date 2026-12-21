#!/usr/bin/env python3
"""Summarise an XD_SAMPLE profile (port/src/host/sample.cpp) by function.

Usage: port_profile.py SAMPLES [--symbolizer llvm-symbolizer] [--top N]

Addresses inside modules that have a PDB next to them (xd-native.exe,
xdrender.dll) are resolved with llvm-symbolizer; others are reported by module.
Prints self time (top of stack) and inclusive time (anywhere on the stack).
Runs on Linux/WSL as well as Windows: Windows module paths are mapped to /mnt.
"""
import argparse
import bisect
import collections
import json
import os
import re
import struct
import subprocess
import sys


def local_path(path):
    if os.name != "nt":
        m = re.match(r"^([A-Za-z]):\\(.*)$", path)
        if m:
            return "/mnt/" + m.group(1).lower() + "/" + m.group(2).replace("\\", "/")
    return path


def section_rvas(path):
    """Virtual addresses of a PE image's sections, 1-based as in PDB records."""
    with open(path, "rb") as f:
        data = f.read(4096)
    pe = struct.unpack_from("<I", data, 0x3C)[0]
    count = struct.unpack_from("<H", data, pe + 6)[0]
    optional = struct.unpack_from("<H", data, pe + 20)[0]
    table = pe + 24 + optional
    return {i + 1: struct.unpack_from("<I", data, table + 40 * i + 12)[0] for i in range(count)}


def publics(pdbutil, image, pdb):
    """Sorted (rva, name) of the function publics in a PDB."""
    rvas = section_rvas(image)
    text = subprocess.run([pdbutil, "dump", "--publics", pdb], capture_output=True, text=True, check=True).stdout
    out = []
    for m in re.finditer(r"S_PUB32 \[size = \d+\] `([^`]*)`\s+flags = ([^,]*), addr = (\d+):(\d+)", text):
        if "function" in m.group(2):
            out.append((rvas.get(int(m.group(3)), 0) + int(m.group(4)), m.group(1)))
    out.sort()
    return out


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("samples")
    parser.add_argument("--symbolizer", default="llvm-symbolizer")
    parser.add_argument("--top", type=int, default=40)
    args = parser.parse_args()

    modules = []  # (base, size, path)
    samples = []
    with open(args.samples) as f:
        for line in f:
            parts = line.split()
            if not parts:
                continue
            if parts[0] == "module":
                modules.append((int(parts[1], 16), int(parts[2], 16), line.split(None, 3)[3].strip()))
            elif parts[0] == "sample":
                samples.append([int(a, 16) for a in parts[1:]])
    modules.sort()
    bases = [m[0] for m in modules]

    def module_of(address):
        i = bisect.bisect_right(bases, address) - 1
        if i >= 0 and address < modules[i][0] + modules[i][1]:
            return i
        return None

    # Resolve every distinct address once per module.
    wanted = collections.defaultdict(set)
    for stack in samples:
        for address in stack:
            i = module_of(address)
            if i is not None:
                wanted[i].add(address)
    names = {}
    for i, addresses in wanted.items():
        base, _, path = modules[i]
        short = os.path.basename(path.replace("\\", "/"))
        local = local_path(path)
        pdb = os.path.splitext(local)[0] + ".pdb"
        if not os.path.exists(pdb):
            for a in addresses:
                names[a] = short
            continue
        ordered = sorted(addresses)
        text = subprocess.run(
            [args.symbolizer, "--obj=" + local, "--relative-address", "--inlining=false", "--functions=short",
             "--output-style=JSON"],
            input="".join("0x%x\n" % (a - base) for a in ordered),
            capture_output=True, text=True, check=True).stdout
        table = None
        for a, line in zip(ordered, text.splitlines()):
            symbols = json.loads(line).get("Symbol") or [{}]
            function = symbols[0].get("FunctionName", "")
            if not function or function == "??":
                # No line info (lowered guest code, host code without -g): nearest public.
                if table is None:
                    pdbutil = args.symbolizer.replace("llvm-symbolizer", "llvm-pdbutil")
                    table = publics(pdbutil, local, pdb)
                    starts = [r for r, _ in table]
                i = bisect.bisect_right(starts, a - base) - 1
                function = table[i][1] if i >= 0 else "%s+0x%x" % (short, a - base)
            names[a] = function
    def name(address):
        return names.get(address, "?")

    total = len(samples)
    if not total:
        print("no samples")
        return
    self_counts = collections.Counter()
    inclusive = collections.Counter()
    by_module = collections.Counter()
    for stack in samples:
        if not stack:
            continue
        self_counts[name(stack[0])] += 1
        i = module_of(stack[0])
        by_module[os.path.basename(modules[i][2].replace("\\", "/")) if i is not None else "?"] += 1
        for function in set(name(a) for a in stack):
            inclusive[function] += 1
    print("%d samples" % total)
    print("\nself time by module:")
    for module, count in by_module.most_common(12):
        print("  %5.1f%%  %s" % (100.0 * count / total, module))
    print("\nself time:")
    for function, count in self_counts.most_common(args.top):
        print("  %5.1f%%  %s" % (100.0 * count / total, function))
    print("\ninclusive time:")
    for function, count in inclusive.most_common(args.top):
        print("  %5.1f%%  %s" % (100.0 * count / total, function))


if __name__ == "__main__":
    sys.exit(main())
