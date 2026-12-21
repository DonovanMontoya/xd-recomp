#!/usr/bin/env python3
"""Measure how much of the xd-decomp source compiles for a 64-bit host.

This is the native-port baseline. For every translation unit the decomp
configures, it runs the host compiler in syntax-only mode with the unit's own
include paths and defines, plus port/include/port/mwcc_compat.h. Failures are
grouped by cause. It also scans each source for hazards that compile but cannot
work on a host as written (fixed console addresses, hardware registers, inline
PowerPC assembly).

A unit passing this check only parses and type-checks on the host. It is not
linked, run, or shown to behave like the original.

Private inputs: the verified retail main.dol is needed to generate the
decomp's data initializer headers. They go under build/port/, which is ignored.
"""
from __future__ import annotations

import argparse
import concurrent.futures
import hashlib
import json
import os
import re
import runpy
import shutil
import subprocess
import sys
from collections import Counter, defaultdict
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
RETAIL_SHA1 = "ff9e752ead9914af0b363ae6c831a34ccce189d2"
PRELUDE = ROOT / "port/include/port/mwcc_compat.h"

# Ordered: the first matching pattern names an error's category.
ERROR_CATEGORIES = [
    ("layout-size-check", re.compile(r"size .*of array .* is negative|array with a negative size|static assertion failed|static_assert")),
    ("inline-asm", re.compile(r"\basm\b|__asm|expected .* before .(nofralloc|entry|blr|mflr|stw|lwz)")),
    ("missing-header", re.compile(r"No such file or directory")),
    ("pointer-width", re.compile(r"cast from .* to .* loses (precision|information)|cast .* pointer .* integer of different size")),
    ("undeclared", re.compile(r"was not declared|undeclared|has not been declared|unknown type name|does not name a type")),
    ("redeclaration", re.compile(r"conflicting (types|declaration)|redefinition|redeclar|previous declaration")),
    ("type-conversion", re.compile(r"invalid conversion|cannot convert|incompatible|narrowing")),
    ("syntax", re.compile(r"expected|stray|unterminated")),
]

# Decomp defines replaced for host builds. MusyX already has a PC target.
HOST_DEFINE_OVERRIDES = {
    "MUSY_TARGET=MUSY_TARGET_DOLPHIN": "MUSY_TARGET=MUSY_TARGET_PC",
}

HAZARDS = {
    # Absolute console RAM addresses such as *(u32*)0x800000F8.
    "fixed-ram-address": re.compile(r"\(\s*(?:volatile\s+)?\w+\s*\*\s*\)\s*0x8[01][0-9A-Fa-f]{6}\b"),
    # Memory-mapped hardware registers (0xCC00xxxx) and the GX write-gather pipe.
    "hardware-register": re.compile(r"0x[Cc][Cc]00[0-9A-Fa-f]{4}\b|\bGXWGFifo\b|__GXFifo|__(?:VI|PI|DSP|AI|SI|EXI|DI|MEM|PE|CP)Regs\b"),
    # Pointer stored in or rebuilt from a 32-bit integer.
    "pointer-as-u32": re.compile(r"\((?:u32|s32|unsigned int|int|unsigned long)\)\s*[&\w>.-]+\s*[+\-]|\(\s*(?:u32|unsigned int)\s*\*\s*\)\s*\("),
    "mwcc-asm": re.compile(r"\basm\s*(?:void|[A-Za-z_]\w*\s*\*?\s*\w+\s*\(|\{)|\bnofralloc\b"),
    "physical-address": re.compile(r"OS(?:Cached|Uncached)To(?:Physical|Cached|Uncached)|OSPhysicalTo(?:Cached|Uncached)"),
}


def sha1(path: Path) -> str:
    h = hashlib.sha1()
    with path.open("rb") as f:
        for block in iter(lambda: f.read(1 << 20), b""):
            h.update(block)
    return h.hexdigest()


def load_decomp_config(decomp: Path):
    """Run the decomp's configure.py with build generation stubbed out."""
    saved = (os.getcwd(), list(sys.path), list(sys.argv))
    os.chdir(decomp)
    sys.path.insert(0, str(decomp))
    sys.argv = [str(decomp / "configure.py")]
    try:
        import tools.project as project  # type: ignore

        project.generate_build = lambda config: None
        project.calculate_progress = lambda config: None
        scope = runpy.run_path(str(decomp / "configure.py"), run_name="__main__")
        from tools.extract_pokecolo_assets import ASSET_GROUPS  # type: ignore
    finally:
        os.chdir(saved[0])
        sys.path[:] = saved[1]
        sys.argv = saved[2]
    return scope["config"], ASSET_GROUPS


def generate_assets(decomp: Path, dol: Path, include_dir: Path, groups) -> None:
    stamp = include_dir / ".source-sha1"
    if stamp.exists() and stamp.read_text().strip() == RETAIL_SHA1:
        return
    for group in groups:
        out = include_dir / "game" / group
        out.mkdir(parents=True, exist_ok=True)
        subprocess.run(
            [sys.executable, "-I", str(decomp / "tools/extract_pokecolo_assets.py"),
             "--dol", str(dol), "--group", group, "--output-dir", str(out)],
            check=True, cwd=decomp,
        )
    stamp.write_text(RETAIL_SHA1 + "\n")


def split_flags(flags):
    for flag in flags:
        parts = flag.split(" ", 1)
        if len(parts) == 2 and parts[0] in ("-i", "-I", "-d", "-D", "-lang", "-RTTI", "-Cpp_exceptions", "-enum"):
            yield parts[0], parts[1]
        else:
            yield flag, None


def host_flags(mw_flags, decomp: Path, asset_include: Path, overrides=True):
    includes, defines, lang = [], [], None
    for flag, value in split_flags(mw_flags):
        if flag in ("-i", "-I") and value:
            path = asset_include if value.startswith("build/") else decomp / value
            includes.append(f"-I{path}")
        elif flag in ("-d", "-D") and value:
            defines.append("-D" + (HOST_DEFINE_OVERRIDES.get(value, value) if overrides else value))
        elif flag.startswith("-D") and len(flag) > 2:
            defines.append("-D" + (HOST_DEFINE_OVERRIDES.get(flag[2:], flag[2:]) if overrides else flag[2:]))
        elif flag == "-lang":
            lang = value
    return includes, defines, lang


def char_flag(mw_flags) -> str:
    """MWCC `-char signed|unsigned`; the last one wins, as on the MWCC command line."""
    result = "-fsigned-char"
    for flag, value in split_flags(mw_flags):
        if flag == "-char" and value in ("signed", "unsigned"):
            result = f"-f{value}-char"
        elif flag in ("-char signed", "-char unsigned"):
            result = "-f" + flag.split()[1] + "-char"
    return result


def classify(stderr: str):
    errors = [line for line in stderr.splitlines() if ": error:" in line or "fatal error:" in line]
    counts = Counter()
    for line in errors:
        for name, pattern in ERROR_CATEGORIES:
            if pattern.search(line):
                counts[name] += 1
                break
        else:
            counts["other"] += 1
    return errors, counts


def scan_hazards(text: str):
    return {name: len(pattern.findall(text)) for name, pattern in HAZARDS.items()}


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--decomp", type=Path,
                        help="decomp tree to check (default: the patched port tree from port_tree.py)")
    parser.add_argument("--dol", type=Path, default=ROOT / "extracted/GXXE01/sys/main.dol")
    parser.add_argument("--out", type=Path, default=ROOT / "build/port/census")
    parser.add_argument("--cc", default=os.environ.get("CC", "gcc"))
    parser.add_argument("--cxx", default=os.environ.get("CXX", "g++"))
    parser.add_argument("--cxx-std", default="gnu++17")
    parser.add_argument("--c-std", default="gnu11")
    parser.add_argument("--jobs", type=int, default=os.cpu_count() or 4)
    parser.add_argument("--only", help="regex selecting unit names")
    parser.add_argument("--target", help="Clang target triple; powerpc-unknown-eabi checks the decomp under "
                        "the retail 32-bit big-endian data model")
    parser.add_argument("--flag", action="append", default=[], help="extra compiler flag (repeatable)")
    args = parser.parse_args()

    if args.decomp is None:
        sys.path.insert(0, str(ROOT / "scripts"))
        import port_tree
        args.decomp = port_tree.materialize(*reversed(port_tree.SERIES["host"]))
    decomp, out = args.decomp.resolve(), args.out.resolve()
    if not (decomp / "configure.py").exists():
        print(f"decomp not found at {decomp}; run: git submodule update --init --checkout lib/xd-decomp", file=sys.stderr)
        return 2
    if not args.dol.exists() or sha1(args.dol) != RETAIL_SHA1:
        print(f"{args.dol} is missing or is not retail GXXE01 (SHA-1 {RETAIL_SHA1})", file=sys.stderr)
        return 2
    for tool in (args.cc, args.cxx):
        if not shutil.which(tool):
            print(f"compiler not found: {tool}", file=sys.stderr)
            return 2

    config, asset_groups = load_decomp_config(decomp)
    asset_include = out / "include"
    generate_assets(decomp, args.dol.resolve(), asset_include, asset_groups)

    units = []
    for lib in config.libs:
        src_dir = decomp / lib.get("src_dir", "src")
        for obj in lib["objects"]:
            source = (decomp / obj.options["src_dir"] if obj.options.get("src_dir") else src_dir) / (obj.options.get("source") or obj.name)
            if not source.exists() or source.suffix not in (".c", ".cp", ".cpp", ".cc"):
                continue
            if args.only and not re.search(args.only, obj.name):
                continue
            flags = list(obj.options.get("cflags") or lib["cflags"]) + list(obj.options.get("extra_cflags") or [])
            units.append((lib["lib"], obj.name, source, flags))

    logs = out / "logs"
    shutil.rmtree(logs, ignore_errors=True)
    logs.mkdir(parents=True)

    clang = "clang" in Path(args.cxx).name
    limit = ["-ferror-limit=50"] if clang else ["-fmax-errors=50"]
    target = [f"--target={args.target}"] if args.target else []
    if target and not clang:
        print("--target needs Clang (set --cc/--cxx)", file=sys.stderr)
        return 2

    def check(unit):
        lib, name, source, flags = unit
        includes, defines, lang = host_flags(flags, decomp, asset_include)
        is_cxx = lang in ("c++", "cplus") or (lang is None and source.suffix != ".c")
        cmd = [args.cxx if is_cxx else args.cc,
               "-x", "c++" if is_cxx else "c",
               f"-std={args.cxx_std if is_cxx else args.c_std}",
               "-fsyntax-only", "-w", char_flag(flags), *limit, *target, *args.flag,
               "-include", str(PRELUDE), *defines, *includes, f"-I{ROOT / 'port/include'}", str(source)]
        proc = subprocess.run(cmd, capture_output=True, text=True, errors="replace")
        errors, counts = classify(proc.stderr)
        if proc.returncode != 0:
            log = logs / (name.replace("/", "__") + ".txt")
            log.write_text(" ".join(cmd) + "\n\n" + proc.stderr)
        hazards = scan_hazards(source.read_text(errors="replace"))
        return {
            "lib": lib, "unit": name, "lang": "c++" if is_cxx else "c",
            "ok": proc.returncode == 0, "errors": len(errors),
            "categories": dict(counts), "first_error": errors[0] if errors else None,
            "hazards": hazards,
        }

    with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
        results = sorted(pool.map(check, units), key=lambda r: r["unit"])

    by_lib = defaultdict(lambda: [0, 0])
    categories, hazards, blocking = Counter(), Counter(), Counter()
    for r in results:
        by_lib[r["lib"]][0] += r["ok"]
        by_lib[r["lib"]][1] += 1
        categories.update(r["categories"])
        hazards.update({k: v for k, v in r["hazards"].items() if v})
        if r["categories"]:
            blocking[max(r["categories"], key=r["categories"].get)] += 1

    passed = sum(r["ok"] for r in results)
    report = {
        "decomp_commit": subprocess.run(["git", "-C", str(ROOT / "lib/xd-decomp"), "rev-parse", "HEAD"],
                                        capture_output=True, text=True).stdout.strip(),
        "port_patches": sorted(p.name for p in (ROOT / "port/patches/xd-decomp").glob("*.patch")),
        "compiler": {"cc": args.cc, "cxx": args.cxx, "c_std": args.c_std, "cxx_std": args.cxx_std,
                     "target": args.target or "host"},
        "units": len(results), "syntax_ok": passed,
        "by_lib": {k: {"ok": v[0], "total": v[1]} for k, v in sorted(by_lib.items())},
        "error_categories": dict(categories.most_common()),
        "units_by_dominant_category": dict(blocking.most_common()),
        "hazard_totals": dict(hazards.most_common()),
        "results": results,
    }
    (out / "report.json").write_text(json.dumps(report, indent=2))

    lines = [
        "# Native port compile census", "",
        f"Decomp `{report['decomp_commit'][:8]}`, {args.cxx} -std={args.cxx_std} / {args.cc} -std={args.c_std}, "
        f"target {args.target or 'host'}, syntax-only.",
        "Passing units only parse and type-check. Nothing is linked or run.", "",
        f"**{passed} / {len(results)} units parse for target {args.target or 'host'}.**", "",
        "| Library | OK | Total |", "|---|---:|---:|",
        *[f"| {k} | {v[0]} | {v[1]} |" for k, v in sorted(by_lib.items())], "",
        "| Error category | Errors | Units where dominant |", "|---|---:|---:|",
        *[f"| {k} | {v} | {blocking.get(k, 0)} |" for k, v in categories.most_common()], "",
        "| Hazard (static scan, all units) | Occurrences |", "|---|---:|",
        *[f"| {k} | {v} |" for k, v in hazards.most_common()], "",
    ]
    (out / "report.md").write_text("\n".join(lines))
    print("\n".join(lines))
    print(f"Full report: {out / 'report.json'}; failing unit logs: {logs}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
