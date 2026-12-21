#!/usr/bin/env python3
"""Run the decomp's HSD archive parser, compiled for the host, over the disc.

Builds port/tools/archive_probe against the patched decomp tree (see
port_tree.py) and runs it on every .fsys in the verified extraction. It reports
how many archives parse, whether every relocation lands inside its archive's
data, and whether every public symbol resolves. This exercises retail-layout
types on real data; it does not load or render anything in the game.
"""
from __future__ import annotations

import argparse
import hashlib
import os
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
RETAIL_SHA1 = "ff9e752ead9914af0b363ae6c831a34ccce189d2"


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--extracted", type=Path, default=ROOT / "extracted/GXXE01")
    parser.add_argument("--cxx", default=os.environ.get("CXX", "g++"))
    args = parser.parse_args()

    dol = args.extracted / "sys/main.dol"
    if not dol.exists() or hashlib.sha1(dol.read_bytes()).hexdigest() != RETAIL_SHA1:
        print(f"{dol} is missing or is not retail GXXE01", file=sys.stderr)
        return 2
    sys.path.insert(0, str(ROOT / "scripts"))
    import port_tree

    tree = port_tree.materialize(*reversed(port_tree.SERIES["host"]))
    out = ROOT / "build/port/probe"
    out.mkdir(parents=True, exist_ok=True)
    decomp_flags = ["-std=gnu++17", "-O2", "-w", "-fsigned-char",
                    "-include", str(ROOT / "port/include/port/mwcc_compat.h"),
                    f"-I{tree / 'include'}", f"-I{ROOT / 'port/include'}", f"-I{ROOT / 'port/tools'}"]
    objects = []
    for source, name in ((ROOT / "port/tools/archive_probe_decomp.cpp", "bridge.o"),
                         (tree / "src/game/maximum/GSAPI/baselib/archive.cpp", "archive.o")):
        subprocess.run([args.cxx, *decomp_flags, "-c", str(source), "-o", str(out / name)], check=True)
        objects.append(str(out / name))
    executable = out / "archive_probe"
    subprocess.run([args.cxx, "-std=c++20", "-O2", "-Wall", "-Wextra",
                    f"-I{ROOT / 'port/include'}", f"-I{ROOT / 'port/tools'}",
                    str(ROOT / "port/tools/archive_probe.cpp"), str(ROOT / "port/src/guest.cpp"),
                    *objects, "-o", str(executable)], check=True)
    return subprocess.run([str(executable), str(args.extracted / "files")]).returncode


if __name__ == "__main__":
    sys.exit(main())
