#!/usr/bin/env python3
"""Guest-model builds of the decomp: PowerPC IR lowered to host code.

The guest model compiles unmodified decomp sources with Clang for
powerpc-unknown-eabi, so every retail struct layout, big-endian value and
32-bit pointer stays exactly as the game expects. port/tools/xdlower then
rewrites that IR for the host CPU: guest memory is a 4 GiB window over the
arena, loads and stores byte-swap, and pointers are 32-bit guest addresses.
The result is native host code; no PowerPC instructions are emulated.

  census  compile, lower and host-compile every configured decomp unit and
          report how far each gets (build/port/guest/report.{md,json})
  probe   run the decomp's HSD archive parser, lowered, over every archive
          on the verified disc

Needs Clang with the PowerPC target and LLVM development files. Set --clang
and --llvm (or XD_CLANG / XD_LLVM) when they are not on PATH.
"""
from __future__ import annotations

import argparse
import concurrent.futures
import json
import os
import re
import shutil
import subprocess
import sys
from collections import Counter, defaultdict
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "scripts"))
import port_census  # noqa: E402

GUEST_TARGET = "powerpc-unknown-eabi"
PRELUDE = ROOT / "port/include/port/mwcc_compat.h"
XDLOWER_SOURCE = ROOT / "port/tools/xdlower/xdlower.cpp"
# MWCC semantics the decomp relies on: no type-based alias
# analysis, wrapping signed arithmetic, no library-call synthesis.
GUEST_FLAGS = [
    f"--target={GUEST_TARGET}", "-O2", "-w", "-fno-strict-aliasing", "-fwrapv",
    "-fno-builtin", "-fno-exceptions", "-fno-rtti", "-fno-threadsafe-statics", "-fms-extensions",
    "-DXD_GUEST_MODEL=1",
    # MWCC dialect that Clang rejects by default.
    "-Wno-error=implicit-function-declaration", "-Wno-error=implicit-int", "-Wno-error=return-type",
    "-Wno-out-of-line-declaration", "-Wno-error=incompatible-function-pointer-types",
    "-Wno-error=int-conversion",
]

LOWER_CATEGORIES = [
    ("inline-asm", re.compile(r"inline asm|asm block|nofralloc|MS-style inline assembly")),
    ("atomics", re.compile(r"atomic")),
    ("exceptions", re.compile(r"exceptions|landingpad|invoke")),
    ("dynamic-alloca", re.compile(r"dynamic alloca")),
    ("alias", re.compile(r"global alias")),
    ("varargs", re.compile(r"variadic|va_start")),
    ("powerpc-intrinsic", re.compile(r"PowerPC intrinsic|pointer intrinsic")),
    ("constant", re.compile(r"unsupported constant|static initializer|relocation")),
]


def build_xdlower(llvm: Path, cxx: str, out: Path) -> Path:
    exe = out / "xdlower"
    if exe.exists() and exe.stat().st_mtime >= XDLOWER_SOURCE.stat().st_mtime:
        return exe
    out.mkdir(parents=True, exist_ok=True)
    libs = sorted((llvm / "lib").glob("libLLVM-*.so")) + sorted((llvm / "lib").glob("libLLVM.dylib"))
    link = [f"-L{llvm / 'lib'}", "-lLLVM" if not libs else f"-l{libs[0].name[3:].split('.so')[0].split('.dylib')[0]}",
            f"-Wl,-rpath,{llvm / 'lib'}"]
    subprocess.run([cxx, "-std=c++17", "-O1", "-fno-rtti", f"-I{llvm / 'include'}",
                    "-D__STDC_CONSTANT_MACROS", "-D__STDC_LIMIT_MACROS", str(XDLOWER_SOURCE), *link,
                    "-o", str(exe)], check=True)
    return exe


def host_target(clang: str, scratch: Path) -> tuple[str, str]:
    scratch.mkdir(parents=True, exist_ok=True)
    empty = scratch / "empty.c"
    empty.write_text("")
    ir = subprocess.run([clang, "-S", "-emit-llvm", "-o", "-", str(empty)], check=True,
                        capture_output=True, text=True).stdout
    triple = re.search(r'^target triple = "([^"]+)"', ir, re.M).group(1)
    layout = re.search(r'^target datalayout = "([^"]+)"', ir, re.M).group(1)
    return triple, layout


class GuestBuilder:
    def __init__(self, args, out: Path, decomp: Path | None = None):
        self.args, self.decomp, self.out = args, decomp, out
        self.xdlower = build_xdlower(args.llvm, args.cxx, out / "tools")
        self.triple, self.layout = host_target(args.clang, out / "tools")
        self.units = {}
        if decomp is None:
            return
        self.config, groups = port_census.load_decomp_config(decomp)
        self.assets = out / "include"
        port_census.generate_assets(decomp, args.dol.resolve(), self.assets, groups)
        for lib in self.config.libs:
            src_dir = decomp / lib.get("src_dir", "src")
            for obj in lib["objects"]:
                source = src_dir / obj.name
                if source.exists() and source.suffix in (".c", ".cp", ".cpp", ".cc"):
                    flags = list(obj.options.get("cflags") or lib["cflags"]) + list(obj.options.get("extra_cflags") or [])
                    self.units[obj.name] = (lib["lib"], source, flags)

    def flags_for(self, unit: str):
        _, source, flags = self.units[unit]
        includes, defines, lang = port_census.host_flags(flags, self.decomp, self.assets, overrides=False)
        is_cxx = lang in ("c++", "cplus") or (lang is None and source.suffix != ".c")
        return includes, defines, is_cxx, port_census.char_flag(flags)

    def build(self, name: str, source: Path, includes, defines, is_cxx: bool, char: str):
        """Returns (stage, object path or None, message)."""
        stem = self.out / "obj" / re.sub(r"[^A-Za-z0-9_.-]", "_", name)
        stem.parent.mkdir(parents=True, exist_ok=True)
        ppc, host, obj = stem.with_suffix(".ppc.bc"), stem.with_suffix(".host.bc"), stem.with_suffix(".o")
        lang = ["-x", "c++", "-std=gnu++17"] if is_cxx else ["-x", "c", "-std=gnu11"]
        clangxx = self.args.clang + "++" if is_cxx and not self.args.clang.endswith("++") else self.args.clang
        step = subprocess.run([clangxx, *lang, *GUEST_FLAGS, char, "-include", str(PRELUDE), *defines, *includes,
                               f"-I{ROOT / 'port/include'}", "-c", "-emit-llvm", str(source), "-o", str(ppc)],
                              capture_output=True, text=True, errors="replace")
        if step.returncode:
            return "guest-compile", None, step.stderr
        module_id = re.sub(r"[^A-Za-z0-9_]", "_", name)
        step = subprocess.run([str(self.xdlower), str(ppc), "-o", str(host), "-triple", self.triple,
                               "-datalayout", self.layout, "-module-id", module_id],
                              capture_output=True, text=True, errors="replace")
        if step.returncode:
            return "lower", None, step.stderr
        step = subprocess.run([self.args.clang, "-O2", "-c", "-w", str(host), "-o", str(obj)],
                              capture_output=True, text=True, errors="replace")
        if step.returncode:
            return "host-compile", None, step.stderr
        return "ok", obj, ""

    def build_unit(self, unit: str):
        includes, defines, is_cxx, char = self.flags_for(unit)
        return self.build(unit, self.units[unit][1], includes, defines, is_cxx, char)


def classify_lower(message: str) -> str:
    for name, pattern in LOWER_CATEGORIES:
        if pattern.search(message):
            return name
    return "other"


def census(builder: GuestBuilder, args) -> int:
    units = [u for u in builder.units if not args.only or re.search(args.only, u)]
    logs = builder.out / "logs"
    shutil.rmtree(logs, ignore_errors=True)
    logs.mkdir(parents=True)

    def run(unit):
        stage, _, message = builder.build_unit(unit)
        if stage != "ok":
            (logs / (unit.replace("/", "__") + ".txt")).write_text(f"{stage}\n\n{message}")
        first = next((l for l in message.splitlines() if "error" in l), message.strip().splitlines()[0] if message.strip() else "")
        return {"lib": builder.units[unit][0], "unit": unit, "stage": stage,
                "reason": classify_lower(message) if stage == "lower" else None, "first_error": first[:300]}

    with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
        results = sorted(pool.map(run, units), key=lambda r: r["unit"])

    stages = Counter(r["stage"] for r in results)
    reasons = Counter(r["reason"] for r in results if r["reason"])
    by_lib = defaultdict(lambda: [0, 0])
    for r in results:
        by_lib[r["lib"]][0] += r["stage"] == "ok"
        by_lib[r["lib"]][1] += 1
    ok = stages["ok"]
    report = {
        "decomp_commit": subprocess.run(["git", "-C", str(builder.decomp), "rev-parse", "HEAD"],
                                        capture_output=True, text=True).stdout.strip(),
        "clang": subprocess.run([args.clang, "--version"], capture_output=True, text=True).stdout.splitlines()[0],
        "host_triple": builder.triple, "units": len(results), "host_objects": ok,
        "stages": dict(stages), "lower_failures": dict(reasons),
        "by_lib": {k: {"ok": v[0], "total": v[1]} for k, v in sorted(by_lib.items())},
        "results": results,
    }
    (builder.out / "report.json").write_text(json.dumps(report, indent=2))
    lines = [
        "# Guest-model build census", "",
        f"Decomp `{report['decomp_commit'][:8]}`, {report['clang']}, guest {GUEST_TARGET} lowered to {builder.triple}.",
        "A unit counts when it compiles for the guest, lowers, and compiles to a host object. Nothing is linked or run.", "",
        f"**{ok} / {len(results)} units reach host object code.**", "",
        "| Stage reached | Units |", "|---|---:|",
        *[f"| {k} | {v} |" for k, v in stages.most_common()], "",
        "| Lowering failure | Units |", "|---|---:|",
        *[f"| {k} | {v} |" for k, v in reasons.most_common()], "",
        "| Library | OK | Total |", "|---|---:|---:|",
        *[f"| {k} | {v[0]} | {v[1]} |" for k, v in sorted(by_lib.items())], "",
    ]
    (builder.out / "report.md").write_text("\n".join(lines))
    print("\n".join(lines))
    print(f"Full report: {builder.out / 'report.json'}; failing unit logs: {logs}")
    return 0


def probe(builder: GuestBuilder, args) -> int:
    objects = []
    archive_unit = "game/maximum/GSAPI/baselib/archive.cpp"
    for unit in (archive_unit,):
        stage, obj, message = builder.build_unit(unit)
        if stage != "ok":
            print(f"{unit}: {stage} failed\n{message}", file=sys.stderr)
            return 1
        objects.append(str(obj))
    includes, defines, _, char = builder.flags_for(archive_unit)
    stage, obj, message = builder.build("archive_probe_guest", ROOT / "port/tools/archive_probe_guest.c",
                                        includes, defines, False, char)
    if stage != "ok":
        print(f"archive_probe_guest.cpp: {stage} failed\n{message}", file=sys.stderr)
        return 1
    objects.append(str(obj))
    exe = builder.out / "archive_probe_guest"
    subprocess.run([args.cxx, "-std=c++20", "-O2", "-Wall", "-Wextra",
                    f"-I{ROOT / 'port/include'}", f"-I{ROOT / 'port/tools'}",
                    str(ROOT / "port/tools/archive_probe.cpp"), str(ROOT / "port/tools/archive_probe_guest_host.cpp"),
                    str(ROOT / "port/src/guest_runtime.cpp"), *objects, "-o", str(exe)], check=True)
    return subprocess.run([str(exe), str(args.extracted / "files")]).returncode


def selftest(builder: GuestBuilder, args) -> int:
    """Disc-free check of the lowering against the PowerPC data model."""
    stage, obj, message = builder.build("lower_cases", ROOT / "tests/guest/lower_cases.c", [], [], False,
                                        "-fsigned-char")
    if stage != "ok":
        print(f"lower_cases.c: {stage} failed\n{message}", file=sys.stderr)
        return 1
    exe = builder.out / "lower_test"
    subprocess.run([args.cxx, "-std=c++17", "-O2", "-Wall", "-Wextra", f"-I{ROOT / 'port/include'}",
                    str(ROOT / "tests/guest/lower_test.cpp"), str(ROOT / "port/src/guest_runtime.cpp"), str(obj),
                    "-o", str(exe)], check=True)
    return subprocess.run([str(exe)]).returncode


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("command", choices=("census", "probe", "selftest"))
    parser.add_argument("--decomp", type=Path, default=ROOT / "lib/xd-decomp",
                        help="decomp tree (default: the pinned, unpatched submodule)")
    parser.add_argument("--extracted", type=Path, default=ROOT / "extracted/GXXE01")
    parser.add_argument("--out", type=Path, default=ROOT / "build/port/guest")
    parser.add_argument("--clang", default=os.environ.get("XD_CLANG", "clang"))
    parser.add_argument("--llvm", type=Path, default=Path(os.environ["XD_LLVM"]) if "XD_LLVM" in os.environ else None,
                        help="LLVM prefix with include/llvm and lib/libLLVM (default: llvm-config --prefix)")
    parser.add_argument("--cxx", default=os.environ.get("CXX", "g++"))
    parser.add_argument("--jobs", type=int, default=os.cpu_count() or 4)
    parser.add_argument("--only", help="regex selecting unit names (census)")
    args = parser.parse_args()
    args.dol = args.extracted / "sys/main.dol"

    needs_disc = args.command != "selftest"
    if needs_disc and (not args.dol.exists() or port_census.sha1(args.dol) != port_census.RETAIL_SHA1):
        print(f"{args.dol} is missing or is not retail GXXE01", file=sys.stderr)
        return 2
    if args.llvm is None:
        config = shutil.which("llvm-config")
        if not config:
            print("LLVM development files not found; set --llvm or XD_LLVM", file=sys.stderr)
            return 2
        args.llvm = Path(subprocess.run([config, "--prefix"], capture_output=True, text=True).stdout.strip())
    if args.command == "selftest":
        return selftest(GuestBuilder(args, args.out.resolve() / "selftest"), args)
    decomp = args.decomp.resolve()
    if not (decomp / "configure.py").exists():
        print(f"decomp not found at {decomp}", file=sys.stderr)
        return 2
    builder = GuestBuilder(args, args.out.resolve(), decomp)
    return census(builder, args) if args.command == "census" else probe(builder, args)


if __name__ == "__main__":
    sys.exit(main())
