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

Needs Clang 18 with the PowerPC target and LLVM development files, found by
port_toolchain.py; set --clang and --llvm (or XD_CLANG / XD_LLVM) to choose others.
On Windows it also needs Visual C++ and the Windows SDK, found the same way.
"""
from __future__ import annotations

import argparse
import concurrent.futures
import hashlib
import itertools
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
import port_link  # noqa: E402
import port_census  # noqa: E402
import port_toolchain  # noqa: E402

GUEST_TARGET = "powerpc-unknown-eabi"
PRELUDE = ROOT / "port/include/port/mwcc_compat.h"
XDLOWER_SOURCE = ROOT / "port/tools/xdlower/xdlower.cpp"
# MWCC semantics the decomp relies on: no type-based alias
# analysis, wrapping signed arithmetic, no library-call synthesis.
GUEST_FLAGS = [
    f"--target={GUEST_TARGET}", "-O2", "-w", "-fno-strict-aliasing", "-fwrapv",
    "-fno-builtin", "-fno-exceptions", "-fno-rtti", "-fno-threadsafe-statics", "-fms-extensions",
    # Freestanding: `void main` is an ordinary function (the decomp's is).
    "-ffreestanding",
    # MWCC's long double is the 64-bit double.
    "-mlong-double-64",
    "-DXD_GUEST_MODEL=1",
    # C++ functions that fall off their end return an undefined value (as in C)
    # instead of being unreachable, so `xdlower -prepare` names them.
    "-fno-strict-return",
    # Keeps Clang's `retval` name, which xdlower uses to find missing returns.
    "-fno-discard-value-names",
    # MWCC dialect that Clang rejects by default.
    "-Wno-error=implicit-function-declaration", "-Wno-error=implicit-int", "-Wno-error=return-type",
    "-Wno-out-of-line-declaration", "-Wno-error=incompatible-function-pointer-types",
    "-Wno-error=int-conversion",
]

if sys.platform == "darwin":
    # LLVM on macOS searches the macOS SDK's libc++ for every C++ compile, the guest's
    # included, and its headers reject a freestanding PowerPC target.
    GUEST_FLAGS.append("-nostdinc++")

LOWER_CATEGORIES = [
    ("inline-asm", re.compile(r"inline asm|asm block|nofralloc|MS-style inline assembly")),
    ("atomics", re.compile(r"atomic")),
    ("exceptions", re.compile(r"exceptions|landingpad|invoke")),
    ("dynamic-alloca", re.compile(r"dynamic alloca")),
    ("missing-return", re.compile(r"undefined value")),
    ("alias", re.compile(r"global alias")),
    ("varargs", re.compile(r"variadic|va_start")),
    ("powerpc-intrinsic", re.compile(r"PowerPC intrinsic|pointer intrinsic")),
    ("constant", re.compile(r"unsupported constant|static initializer|relocation")),
]


HOOKS_MANIFEST = ROOT / "port/hooks.txt"
SELFTEST_HOOKS = ROOT / "tests/guest/hooks_selftest.txt"


class HookRule:
    """One rule of a hook manifest (format: port/tools/xdlower/xdlower.cpp, "hook manifest")."""

    def __init__(self, line: int, text: str, kind: str, unit: str, symbol: str, callee: str, alias: str):
        self.line, self.text, self.kind, self.unit = line, text, kind, unit
        self.symbol, self.callee, self.alias = symbol, callee, alias

    @property
    def static(self) -> bool:
        return bool(self.unit)

    def host_names(self) -> dict[str, str]:
        """Host symbols of the rule: 'hook' (the host defines it), 'orig' and 'data' (guest defines them)."""
        if self.kind == "export":
            return {"data": f"xdg_xd_data${self.alias}"}
        if self.kind == "redirect" or self.static:
            names = {"hook": f"xdg_xd_hook${self.alias}"}
            if self.kind == "wrap":
                names["orig"] = f"xdg_xd_orig${self.alias}"
            return names
        return {"hook": f"xdg_{self.symbol}", "orig": f"xdg_{self.symbol}$xd_orig"}


def write_lf(path: Path, text: str) -> None:
    """Writes UTF-8 text with LF line endings on every platform: xdlower and Clang read these files."""
    path.write_text(text, encoding="utf-8", newline="\n")


def parse_hooks(path: Path) -> list[HookRule]:
    """Parses a hook manifest with the checks xdlower applies; raises ValueError by line."""
    rules, aliases, targets = [], set(), set()
    header = False
    for n, raw in enumerate(path.read_text().splitlines(), 1):
        words = raw.split("#", 1)[0].split()
        if not words:
            continue
        where = f"{path}:{n}: "
        if not header:
            if words != ["xd-hooks", "1"]:
                raise ValueError(where + "a hook manifest starts with the line 'xd-hooks 1'")
            header = True
            continue
        text = " ".join(words)
        kind, callee = words[0], ""
        if kind in ("wrap", "export") and len(words) == 3:
            target, alias = words[1], words[2]
        elif kind == "redirect" and len(words) == 5 and words[2] == "->":
            target, callee, alias = words[1], words[3], words[4]
        else:
            raise ValueError(where + f"expected 'wrap|export SYMBOL ALIAS' or 'redirect CALLER -> CALLEE ALIAS': {text}")
        unit, sep, symbol = target.partition("::")
        if not sep:
            unit, symbol = "", unit
        if not symbol or re.search(r"[$:]", symbol):
            raise ValueError(where + f"bad symbol name in: {text}")
        if not re.fullmatch(r"[A-Za-z_]\w*", alias):
            raise ValueError(where + f"alias '{alias}' is not a C identifier: {text}")
        if alias in aliases:
            raise ValueError(where + f"alias '{alias}' is used twice: {text}")
        aliases.add(alias)
        if kind == "export" and not unit:
            raise ValueError(where + f"export names a static as UNIT::NAME (an external variable is already "
                                     f"xdg_{symbol}): {text}")
        key = (kind, unit, symbol, callee) if kind == "redirect" else ("def", unit, symbol)
        if key in targets:
            raise ValueError(where + f"a second rule for the same symbol: {text}")
        targets.add(key)
        rules.append(HookRule(n, text, kind, unit, symbol, callee, alias))
    if not header:
        raise ValueError(f"{path}: a hook manifest starts with the line 'xd-hooks 1'")
    return rules


def hooks_header(rules: list[HookRule], manifest: Path, digest: str) -> str:
    """C header with the host names of every rule as XDH_<alias> macros (XDH_<alias>_ORIG for wraps)."""
    lines = [f"/* Generated by scripts/port_guest.py from {manifest.name} (sha256 {digest[:16]}). Do not edit.",
             " * Host code defines XDH_<alias> for wraps and redirects, calls XDH_<alias>_ORIG",
             " * for the wrapped original, and reads XDH_<alias> (a guest address holder) for exports. */",
             "#pragma once", f'#define XDH_HOOKS_SHA256 "{digest}"']
    for r in rules:
        lines.append(f"/* line {r.line}: {r.text} */")
        names = r.host_names()
        lines.append(f"#define XDH_{r.alias} {names.get('data') or names['hook']}")
        if "orig" in names:
            lines.append(f"#define XDH_{r.alias}_ORIG {names['orig']}")
    return "\n".join(lines) + "\n"


def check_hook_reports(rules: list[HookRule], reports: dict[str, str]) -> list[str]:
    """Every rule must apply in exactly one unit; reports map unit -> xdlower -hooks-report text."""
    applied, local = defaultdict(list), defaultdict(list)
    for unit, text in reports.items():
        for line in text.splitlines():
            number, status, _ = line.split("\t", 2)
            (applied if status == "applied" else local)[int(number)].append(unit)
    problems = []
    for r in rules:
        units = applied.get(r.line, [])
        if len(units) == 1:
            continue
        if units:
            problems.append(f"hook rule at line {r.line} '{r.text}' applied in {len(units)} units: {sorted(units)}")
            continue
        hint = ""
        if local.get(r.line):
            hint = f"; {r.symbol} is a static in {sorted(local[r.line])}: write it as UNIT::{r.symbol}"
        problems.append(f"hook rule at line {r.line} '{r.text}' matched no unit"
                        f"{' (unit ' + r.unit + ' is not built)' if r.unit else ''}{hint}")
    return problems


def parse_definitions(text: str):
    """Yields (name, signature or None for data, strong) from `xdlower -list-definitions`."""
    for line in text.splitlines():
        fields = line.split("\t")
        kind = fields[3] if len(fields) > 3 else ""
        if kind.startswith("data"):
            yield fields[0], None, kind == "data"
        else:
            yield fields[0], "\t".join(fields[1:3]), kind != "weak"


# Clang 18 with a newer MSVC STL: the STL's compiler version check is advisory, and its
# failed-precondition handler otherwise uses a builtin that Clang 18 does not have.
MSVC_STL_FLAGS = ["-D_ALLOW_COMPILER_AND_STL_VERSION_MISMATCH", "-D_MSVC_STL_USE_ABORT_AS_DOOM_FUNCTION",
                  "-D_CRT_SECURE_NO_WARNINGS",
                  # C++20 layout traits need compiler builtins newer than Clang 18; nothing here uses them.
                  "-D__is_layout_compatible(...)=false", "-D__is_pointer_interconvertible_base_of(...)=false"]


def build_xdlower(llvm: Path, cxx: str, out: Path) -> Path:
    exe = out / ("xdlower" + port_toolchain.EXE)
    # It links LLVM's libraries, so another LLVM needs another build.
    stamp = exe.with_name("xdlower.llvm")
    built_with = f"{llvm} {(llvm / 'include/llvm/Config/llvm-config.h').stat().st_mtime_ns}"
    if (exe.exists() and exe.stat().st_mtime >= XDLOWER_SOURCE.stat().st_mtime
            and stamp.exists() and stamp.read_text(encoding="utf-8") == built_with):
        return exe
    out.mkdir(parents=True, exist_ok=True)
    shared = sorted((llvm / "lib").glob("libLLVM-*.so")) + sorted((llvm / "lib").glob("libLLVM.dylib"))
    static = not shared and ((llvm / "lib/libLLVMCore.a").exists() or (llvm / "lib/LLVMCore.lib").exists())
    command = [cxx, "-std=c++17", "-O1", "-fno-rtti", f"-I{llvm / 'include'}",
               "-D__STDC_CONSTANT_MACROS", "-D__STDC_LIMIT_MACROS"]
    if sys.platform == "win32":
        # The release libraries use the DLL C runtime. Clang finds Visual C++ itself.
        command[0] = str(llvm / "bin/clang++")
        command += ["-w", "-fms-runtime-lib=dll", *MSVC_STL_FLAGS]
    if static:
        # LLVM's release packages: one archive per component, dependents listed first.
        libs = subprocess.run([str(llvm / "bin/llvm-config"), "--link-static", "--libnames", "irreader", "bitwriter",
                               "passes", "transformutils"], check=True, capture_output=True, text=True).stdout
        link = [str(llvm / "lib" / name) for name in libs.split()]
        # clang++ would add the static C runtime to the link by itself (-nostdlib).
        link += {"win32": ["-nostdlib", "-lmsvcrt", "-lmsvcprt", "-lvcruntime", "-lucrt", "-lkernel32", "-lntdll",
                           "-lpsapi", "-lshell32", "-lole32", "-luuid", "-ladvapi32", "-lws2_32"],
                 "darwin": ["-lz", "-lcurses"]}.get(sys.platform, ["-lpthread", "-ldl", "-lm"])
    else:
        name = shared[0].name[3:].split(".so")[0].split(".dylib")[0] if shared else "LLVM"
        link = [f"-L{llvm / 'lib'}", f"-l{name}", f"-Wl,-rpath,{llvm / 'lib'}"]
    subprocess.run([*command, str(XDLOWER_SOURCE), *link, "-o", str(exe)], check=True)
    stamp.write_text(built_with, encoding="utf-8")
    return exe


def triple_is_coff(triple: str) -> bool:
    return "windows-msvc" in triple or "windows-coff" in triple


def host_target(clang: str, scratch: Path, target_flags: list[str] | None = None) -> tuple[str, str]:
    scratch.mkdir(parents=True, exist_ok=True)
    empty = scratch / "empty.c"
    write_lf(empty, "")
    ir = subprocess.run([clang, *(target_flags or []), "-S", "-emit-llvm", "-o", "-", str(empty)], check=True,
                        capture_output=True, text=True).stdout
    triple = re.search(r'^target triple = "([^"]+)"', ir, re.M).group(1)
    layout = re.search(r'^target datalayout = "([^"]+)"', ir, re.M).group(1)
    return triple, layout


# Units MWCC builds with `-lang c` whose headers use C++ declarations that its C
# mode accepts. Clang compiles them as C++; their own `extern "C"` blocks keep
# every symbol name unchanged.
CXX_FOR_LANG_C = {"game/menuPdaDPMonitor.cpp", "game/menuPdaMemoListXD.cpp"}


# Decomp code the host platform layer replaces instead of compiling
# (docs/native-port.md, "Platform layer"): hardware-facing SDK libraries, the
# debugger, MWCC runtime assembly, and C library routines that are faster as
# host code over guest memory.
HOST_LIBS = {
    "os", "dvd", "vi", "pad", "si", "card", "ai", "dsp", "ar", "exi", "db", "base", "perf", "gba",
    "Dolphin EXIBios", "OdemuExi2", "amcstubs", "odenotstub", "TRK_MINNOW_DOLPHIN",
}
HOST_UNITS = {
    "PowerPC_EABI_Support/MSL_C/MSL_Common/Src/mem.c",
    "PowerPC_EABI_Support/MSL_C/MSL_Common/Src/mem_funcs.c",
    "PowerPC_EABI_Support/MSL_C/MSL_Common/Src/string.c",
    "PowerPC_EABI_Support/Runtime/Src/__mem.c",
    "PowerPC_EABI_Support/Runtime/Src/runtime.c",
    "PowerPC_EABI_Support/Runtime/Src/__init_cpp_exceptions.cpp",
    # MusyX's AI/DSP glue: the host mixes voices in software.
    "musyx/runtime/hw_dolphin.c",
    # THP video decoding is paired-single assembly; the host decodes (thp.cpp).
    "game/pxdvs/GSAPI/GSmovie/THPDec.cpp",
}


class GuestBuilder:
    def __init__(self, args, out: Path, decomp: Path | None = None):
        self.args, self.decomp, self.out = args, decomp, out
        self.xdlower = build_xdlower(args.llvm, args.cxx, out / "tools")
        self.triple, self.layout = host_target(args.clang, out / "tools", host_target_flags(args))
        self.units = {}
        self.set_hooks(Path(getattr(args, "hooks", None) or HOOKS_MANIFEST))
        if decomp is None:
            return
        self.config, groups = port_census.load_decomp_config(decomp)
        self.assets = out / "include"
        port_census.generate_assets(decomp, args.dol.resolve(), self.assets, groups)
        for lib in self.config.libs:
            src_dir = decomp / lib.get("src_dir", "src")
            for obj in lib["objects"]:
                source = (decomp / obj.options["src_dir"] if obj.options.get("src_dir") else src_dir) / (obj.options.get("source") or obj.name)
                if source.exists() and source.suffix in (".c", ".cp", ".cpp", ".cc"):
                    flags = list(obj.options.get("cflags") or lib["cflags"]) + list(obj.options.get("extra_cflags") or [])
                    self.units[obj.name] = (lib["lib"], source, flags)

    def flags_for(self, unit: str):
        _, source, flags = self.units[unit]
        includes, defines, lang = port_census.host_flags(flags, self.decomp, self.assets, overrides=False)
        is_cxx = lang in ("c++", "cplus") or (lang is None and source.suffix != ".c") or unit in CXX_FOR_LANG_C
        if "-DMUSY_TARGET=MUSY_TARGET_DOLPHIN" in defines:
            # MusyX compares MUSY_TARGET before platform.h defines the target
            # names; give them their values so those checks see Dolphin.
            defines = [*defines, "-DMUSY_TARGET_PC=0", "-DMUSY_TARGET_DOLPHIN=1"]
        return includes, defines, is_cxx, port_census.char_flag(flags)

    signatures: Path | None = None
    # Names with a strong definition in some unit or the host (COFF lowering drops
    # weak copies of them; MSVC link.exe cannot merge a weak copy with a strong one).
    strong: Path | None = None
    # Host definitions of guest symbols (name -> signature tokens); pass 2 adapts
    # every call, unprototyped ones included, to these exact prototypes.
    host_signatures: dict = {}
    host_data: set = set()  # guest data names the host defines

    def set_hooks(self, manifest: Path) -> None:
        """Selects the hook manifest every prepare step applies, and writes its host header."""
        self.hooks = manifest.resolve()
        try:
            self.hook_rules = parse_hooks(self.hooks)
        except ValueError as e:
            raise SystemExit(f"hook manifest: {e}")
        self.hooks_digest = hashlib.sha256(self.hooks.read_bytes()).hexdigest()
        self.hooks_include = self.out / "hooks"
        self.hooks_include.mkdir(parents=True, exist_ok=True)
        header = self.hooks_include / "xd_hooks.h"
        text = hooks_header(self.hook_rules, self.hooks, self.hooks_digest)
        if not header.exists() or header.read_text() != text:
            write_lf(header, text)

    def hook_reports(self, units) -> dict[str, str]:
        reports = {}
        for unit in units:
            path = self.stem(unit).with_suffix(".hooks.txt")
            reports[unit] = path.read_text() if path.exists() else ""
        return reports

    # Records the manifest the objects in this tree were prepared with; --reuse
    # refuses objects prepared with another (every unit must be rebuilt).
    def hooks_stamp(self) -> Path:
        return self.out / "hooks.stamp"

    def stem(self, name: str) -> Path:
        stem = self.out / "obj" / re.sub(r"[^A-Za-z0-9_.-]", "_", name)
        stem.parent.mkdir(parents=True, exist_ok=True)
        return stem

    def build(self, name: str, source: Path, includes, defines, is_cxx: bool, char: str):
        """Returns (stage, object path or None, message)."""
        stage, message = self.compile_guest(name, source, includes, defines, is_cxx, char)
        if stage != "ok":
            return stage, None, message
        return self.lower(name)

    def compile_guest(self, name: str, source: Path, includes, defines, is_cxx: bool, char: str):
        stem = self.stem(name)
        ppc, pre = stem.with_suffix(".ppc.bc"), stem.with_suffix(".pre.bc")
        # MWCC implements C99 and C++98.
        lang = ["-x", "c++", "-std=gnu++98"] if is_cxx else ["-x", "c", "-std=gnu99"]
        clangxx = self.args.clang + "++" if is_cxx and not self.args.clang.endswith("++") else self.args.clang
        # Front end only: xdlower -prepare marks hardware register accesses
        # volatile before the -O2 pipeline (opt) can merge or drop them.
        step = subprocess.run([clangxx, *lang, *GUEST_FLAGS, char, "-include", str(PRELUDE), *defines, *includes,
                               # __FILE__ strings land in guest memory: keep them, and so its layout,
                               # the same in every checkout and on every system.
                               f"-I{ROOT / 'port/include'}", f"-fmacro-prefix-map={ROOT.as_posix()}=xd-recomp",
                               "-Xclang", "-disable-llvm-passes", "-c", "-emit-llvm",
                               source.as_posix(), "-o", str(pre)],
                              capture_output=True, text=True, errors="replace")
        if step.returncode:
            return "guest-compile", step.stderr
        report = stem.with_suffix(".hooks.txt")
        report.unlink(missing_ok=True)
        step = subprocess.run(self.xdlower_cmd(name, pre, pre, "-prepare", "-hooks", str(self.hooks),
                                               "-hooks-report", str(report)),
                              capture_output=True, text=True, errors="replace")
        if step.returncode:
            return "lower", step.stderr
        step = subprocess.run([llvm_tool(self.args, "opt"), "-O2", str(pre), "-o", str(ppc)],
                              capture_output=True, text=True, errors="replace")
        if step.returncode:
            return "guest-compile", step.stderr
        return "ok", ""

    def xdlower_cmd(self, name: str, ppc: Path, out: Path, *extra: str) -> list[str]:
        module_id = re.sub(r"[^A-Za-z0-9_]", "_", name)
        return [str(self.xdlower), str(ppc), "-o", str(out), "-triple", self.triple, "-datalayout", self.layout,
                "-module-id", module_id, *extra]

    def definitions(self, name: str):
        """Returns (stage, definition lines or message) for a unit already compiled for the guest."""
        stem = self.stem(name)
        out = stem.with_suffix(".defs.txt")
        step = subprocess.run(self.xdlower_cmd(name, stem.with_suffix(".ppc.bc"), out, "-list-definitions"),
                              capture_output=True, text=True, errors="replace")
        if step.returncode:
            return "lower", step.stderr
        return "ok", out.read_text()

    def lower(self, name: str):
        stem = self.stem(name)
        ppc, host, obj = stem.with_suffix(".ppc.bc"), stem.with_suffix(".host.bc"), stem.with_suffix(".o")
        extra = ["-signatures", str(self.signatures)] if self.signatures else []
        if self.strong and triple_is_coff(self.triple):
            extra += ["-strong", str(self.strong)]
        step = subprocess.run(self.xdlower_cmd(name, ppc, host, *extra),
                              capture_output=True, text=True, errors="replace")
        if step.returncode:
            return "lower", None, step.stderr
        step = subprocess.run([self.args.clang, *host_target_flags(self.args), "-O2", "-c", "-w", str(host),
                               "-o", str(obj)],
                              capture_output=True, text=True, errors="replace")
        if step.returncode:
            return "host-compile", None, step.stderr
        return "ok", obj, ""

    def build_unit(self, unit: str):
        includes, defines, is_cxx, char = self.flags_for(unit)
        return self.build(unit, self.units[unit][1], includes, defines, is_cxx, char)

    def build_units(self, units: list[str], jobs: int) -> dict[str, tuple]:
        """Builds units in two passes so every call is lowered against its definition.

        Pass 1 compiles each unit for the guest and lists its external definitions;
        pass 2 lowers each unit with the merged map. Returns unit -> (stage, obj, message).
        """
        # --progress numbers finished work as Ninja does; setup.py reads it.
        done = itertools.count(1)

        def tick(unit):
            if getattr(self.args, "progress", False):
                print(f"[{next(done)}/{2 * len(units)}] {unit}", flush=True)

        def first(unit):
            result = guest_pass(unit)
            tick(unit)
            return result

        def guest_pass(unit):
            includes, defines, is_cxx, char = self.flags_for(unit)
            stage, message = self.compile_guest(unit, self.units[unit][1], includes, defines, is_cxx, char)
            if stage != "ok":
                return stage, message
            return self.definitions(unit)

        self.hooks_stamp().unlink(missing_ok=True)
        with concurrent.futures.ThreadPoolExecutor(jobs) as pool:
            listed = dict(zip(units, pool.map(first, units)))
        write_lf(self.hooks_stamp(), self.hooks_digest + "\n")
        merged: dict[str, str] = {}
        strong: set[str] = set()
        self.definition_conflicts = defaultdict(set)
        for unit in sorted(listed):
            stage, text = listed[unit]
            if stage != "ok":
                continue
            for name, sig, is_strong in parse_definitions(text):
                if is_strong:
                    strong.add(name)
                if sig is None:
                    continue
                if name in merged and merged[name] != sig:
                    self.definition_conflicts[name].update({merged[name], sig})
                merged.setdefault(name, sig)
        for name, sig in self.host_signatures.items():
            if name in merged and merged[name] != sig:
                self.definition_conflicts[name].update({merged[name], f"host: {sig}"})
            merged[name] = sig
            strong.add(name)
        strong |= self.host_data
        self.signatures = self.out / "signatures.tsv"
        write_lf(self.signatures, "".join(f"{n}\t{sg}\n" for n, sg in sorted(merged.items())))
        self.strong = self.out / "strong.txt"
        write_lf(self.strong, "".join(f"{n}\n" for n in sorted(strong)))

        def second(unit):
            stage, message = listed[unit]
            result = (stage, None, message) if stage != "ok" else self.lower(unit)
            tick(unit)
            return result

        with concurrent.futures.ThreadPoolExecutor(jobs) as pool:
            return dict(zip(units, pool.map(second, units)))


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

    built = builder.build_units(units, args.jobs)

    def run(unit):
        stage, _, message = built[unit]
        if stage != "ok":
            write_lf(logs / (unit.replace("/", "__") + ".txt"), f"{stage}\n\n{message}")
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
    write_lf(builder.out / "report.json", json.dumps(report, indent=2))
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
    write_lf(builder.out / "report.md", "\n".join(lines))
    print("\n".join(lines))
    print(f"Full report: {builder.out / 'report.json'}; failing unit logs: {logs}")
    return 0


def game_units(builder: GuestBuilder) -> list[str]:
    return sorted(u for u, (lib, _, _) in builder.units.items() if lib not in HOST_LIBS and u not in HOST_UNITS)


def llvm_tool(args, name: str) -> str:
    return str(args.llvm / "bin" / (name + port_toolchain.EXE))


LINKAGE_WORDS = {"weak_odr", "linkonce_odr", "weak", "linkonce", "internal", "private", "external", "dso_local",
                 "hidden", "protected", "available_externally", "noundef", "unnamed_addr", "local_unnamed_addr",
                 "x86_64_sysvcc"}

GUEST_CC = "x86_64_sysvcc"
_IR_GUEST_DEFINE = re.compile(r'^(define|declare) (?!x86_64_sysvcc )(?=[^@]*@"?xdg_)', re.M)
_IR_GUEST_CALL = re.compile(r'^(\s*(?:%\S+ = )?(?:tail |musttail )?)call (?!x86_64_sysvcc )(?=[^@]*@"?xdg_)', re.M)


def guest_cc_ir(text: str, args) -> str:
    """Generated IR that defines, declares or calls guest functions uses the guest
    calling convention, which differs from the C convention on Windows x86-64
    (xdlower guestCallingConvention, XD_GUEST_ABI)."""
    if not (is_windows_target(args) and "x86_64" in args.host_triple):
        return text
    return _IR_GUEST_CALL.sub(rf"\1call {GUEST_CC} ", _IR_GUEST_DEFINE.sub(rf"\1 {GUEST_CC} ", text))


MACHO_SYMBOL = re.compile(r"^\s*[0-9a-fA-F]*\s*\(([^)]*)\) (.*?)external (?:\[.*?\] )?_(\S+)")


def object_symbols(args, obj: Path):
    """Yields (name, 'U', 'strong' or 'weak') for each external symbol of a host object.

    Mach-O names carry a leading underscore, and only `llvm-nm -m` tells weak
    definitions from strong ones there; the -P letters do so for ELF and COFF.
    """
    macho = sys.platform == "darwin" and not getattr(args, "host_triple", None)
    out = subprocess.run([llvm_tool(args, "llvm-nm"), "-m" if macho else "-P", str(obj)], capture_output=True,
                         text=True, check=True).stdout
    for line in out.splitlines():
        if macho:
            m = MACHO_SYMBOL.match(line)
            if m and "non-" not in m.group(2):
                section, attributes, name = m.groups()
                yield name, "U" if section == "undefined" else "weak" if "weak" in attributes else "strong"
            continue
        parts = line.split()
        if len(parts) < 2:
            continue
        name, kind = parts[0], parts[1]
        if kind == "U":
            yield name, "U"
        elif kind in "TDBRVW":
            yield name, "strong" if kind in "TDBR" else "weak"


def link_check(builder: GuestBuilder, args) -> int:
    """Builds the game's guest objects and lists what the host must provide."""
    units = game_units(builder)
    if args.reuse:
        stamp = builder.hooks_stamp()
        if not stamp.exists() or stamp.read_text().strip() != builder.hooks_digest:
            print(f"--reuse: the guest objects in {builder.out} were not prepared with {builder.hooks} as it is now "
                  f"(sha256 {builder.hooks_digest[:16]}); rebuild without --reuse", file=sys.stderr)
            return 1
        objs = {u: builder.stem(u).with_suffix(".o") for u in units}
        built_by_unit = {u: ("ok", o, "") if o.exists() else ("missing", None, "not built") for u, o in objs.items()}
        builder.definition_conflicts = {}
    else:
        built_by_unit = builder.build_units(units, args.jobs)
    built = [built_by_unit[u] for u in units]
    for name, sigs in sorted(builder.definition_conflicts.items()):
        print(f"definition signatures differ for {name}: {sorted(sigs)}", file=sys.stderr)
    failed = [(u, b) for u, b in zip(units, built) if b[0] != "ok"]
    for unit, (stage, _, message) in failed:
        print(f"{unit}: {stage}\n{message[:2000]}", file=sys.stderr)
    if failed:
        return 1
    hook_problems = check_hook_reports(builder.hook_rules, builder.hook_reports(units))
    for p in hook_problems:
        print(p, file=sys.stderr)
    if hook_problems:
        return 1
    objects = [b[1] for b in built]
    defined, undefined = defaultdict(list), defaultdict(set)
    for unit, obj in zip(units, objects):
        for name, kind in object_symbols(args, obj):
            if kind == "U":
                undefined[name].add(unit)
            else:
                # Weak copies (C inline, C++ vague linkage) may repeat; only strong ones collide.
                defined[name].append((unit, kind == "strong"))
    imports = {n: us for n, us in undefined.items() if n not in defined}
    duplicates = {n: [u for u, strong in us if strong] for n, us in defined.items() if n.startswith("xdg_")}
    duplicates = {n: us for n, us in duplicates.items() if len(us) > 1}
    # Exact lowered signatures of every guest symbol, from the host bitcode.
    signatures, defined_sigs, declared = {}, {}, defaultdict(dict)
    alias = re.compile(r'^@"?([^" ]+)"? = .*\balias \S.*, ptr @"?([^"]+)"?$')
    alias_of = {}
    decl = re.compile(r"^(declare|define) (?:[a-z_]+ )*?(.*?) @\"?([^\"(]+)\"?\((.*?)\)[^)]*$")
    for unit, obj in zip(units, objects):
        text = subprocess.run([llvm_tool(args, "llvm-dis"), str(obj)[:-len(".o")] + ".host.bc", "-o", "-"],
                              capture_output=True, text=True, check=True).stdout
        for line in text.splitlines():
            a = alias.match(line)
            if a:
                alias_of[a.group(1)] = a.group(2)
                continue
            m = decl.match(line)
            if not m:
                continue
            kind, ret, name, params = m.groups()
            ret = " ".join(w for w in ret.split() if w not in LINKAGE_WORDS)
            params = re.sub(r" %[\w.]+", "", params)  # drop argument names of definitions
            sig = f"{ret} ({params})"
            if kind == "declare":
                declared[name][unit] = sig
            if kind == "declare" and name in imports:
                signatures.setdefault(name, sig)
            elif kind == "define" and name in defined:
                defined_sigs.setdefault(name, sig)
    out = builder.out / "link"
    out.mkdir(parents=True, exist_ok=True)
    for name, target in alias_of.items():  # e.g. complete constructors aliasing base ones
        if name in defined and target in defined_sigs:
            defined_sigs.setdefault(name, defined_sigs[target])
    guest_defs = {n: defined_sigs.get(n, "") for n in defined if n.startswith("xdg_")}
    guest_imps = {n: signatures.get(n, "") for n in imports if n.startswith("xdg_")}
    # A guest call through a declaration that disagrees with the definition would pass or
    # read the wrong host registers; list every one so it is fixed at the source.
    conflicts = {}
    for name, by_unit in declared.items():
        if name not in defined_sigs or not name.startswith("xdg_"):
            continue
        want = port_link.plain_signature(defined_sigs[name])
        bad = {u: sg for u, sg in by_unit.items() if port_link.plain_signature(sg) != want}
        if bad:
            conflicts[name] = {"definition": defined_sigs[name], "declarations": bad}
    # Hooks (port/hooks.txt): the host defines each hook; a global wrapper takes the
    # wrapped definition's place, so MWCC- and Itanium-named imports of it bridge to
    # the wrapper. Originals ($xd_orig) are never bridge candidates.
    hooks = {}
    for r in builder.hook_rules:
        names = r.host_names()
        if "hook" not in names:
            continue
        sig = defined_sigs.get(names["orig"]) if "orig" in names else signatures.get(names["hook"])
        if not sig:
            print(f"hook rule at line {r.line} '{r.text}': no lowered signature for {names['hook']}", file=sys.stderr)
            return 1
        hooks[names["hook"]] = {"rule": f"line {r.line}: {r.text}", "alias": r.alias, "signature": sig,
                                "declarations": declared.get(names["hook"], {})}
    bridge_defs = {n: s for n, s in guest_defs.items() if "$xd_" not in n}
    bridge_defs.update({n: h["signature"] for n, h in hooks.items() if "$" not in n})
    bridge_imps = {n: s for n, s in guest_imps.items() if "$xd_" not in n}
    ir, bridged, aliases, problems = port_link.bridge(bridge_imps, bridge_defs, llvm_tool(args, "llvm-cxxfilt"))
    bridged_signatures = {n: guest_imps[n] for n in bridged}
    write_lf(out / "bridge.ll", guest_cc_ir(ir, args))
    write_lf(out / "definitions.json", json.dumps(guest_defs, indent=0, sort_keys=True))
    write_lf(out / "aliases.txt", "".join(f"{a}={d}\n" for a, d in sorted(aliases.items())))
    for n in list(bridged) + list(aliases):
        imports.pop(n)
    guest = sorted(n for n in imports if n.startswith("xdg_"))
    other = sorted(n for n in imports if not n.startswith("xdg_"))
    report = {"units": len(units), "guest_imports": {n: {"signature": signatures.get(n, ""),
                                                          "units": sorted(imports[n])} for n in guest},
              "host_imports": other, "duplicate_definitions": {n: sorted(us) for n, us in duplicates.items()},
              "bridged": bridged, "bridged_signatures": bridged_signatures, "data_aliases": aliases,
              "bridge_problems": problems, "signature_conflicts": conflicts,
              "hooks": {"manifest": str(builder.hooks), "sha256": builder.hooks_digest,
                        "rules": len(builder.hook_rules), "host_definitions": hooks}}
    write_lf(out / "imports.json", json.dumps(report, indent=2))
    lines = [f"{len(units)} guest units, {len(guest)} guest imports, {len(other)} runtime imports, "
             f"{len(duplicates)} duplicate guest definitions, {len(bridged)} bridged, {len(aliases)} data aliases, "
             f"{len(problems)} bridge problems, {len(conflicts)} signature conflicts, "
             f"{len(builder.hook_rules)} hook rules ({len(hooks)} host hook definitions)", ""]
    lines += [f"{n[4:]}\t{signatures.get(n, '?')}\t{len(imports[n])}" for n in guest]
    lines += ["", "# Bridge problems"] + [f"{n[4:]}\t{why}" for n, why in sorted(problems.items())]
    lines += ["", "# Signature conflicts (definition, then each disagreeing declaration)"]
    for n, c in sorted(conflicts.items()):
        lines.append(f"{n[4:]}\t{c['definition']}")
        lines += [f"\t{u}\t{sg}" for u, sg in sorted(c["declarations"].items())]
    write_lf(out / "imports.txt", "\n".join(lines) + "\n")
    print(lines[0])
    for n, why in sorted(problems.items()):
        print(f"bridge: {n[4:]}: {why}", file=sys.stderr)
    print(f"Report: {out / 'imports.json'}, {out / 'imports.txt'}, {out / 'bridge.ll'}")
    return 0


HOST_SOURCES = [ROOT / "port/src/guest_runtime.cpp", *sorted((ROOT / "port/src/host").glob("*.cpp"))]
HOST_CXXFLAGS = ["-std=c++20", "-O2", "-Wall", "-Wextra", "-Wno-unused-parameter", "-fno-strict-aliasing",
                 f"-I{ROOT / 'port/include'}"]
if sys.platform == "darwin":
    # arm64 has fused multiply-add, which Clang would use within host expressions;
    # the other hosts' baseline x86-64 has none, so keep the same arithmetic.
    HOST_CXXFLAGS.append("-ffp-contract=off")
LCF_SYMBOL = re.compile(r"^\s*(\w+)\s*=\s*(\w+)\s*\+\s*(0x[0-9A-Fa-f]+|\d+)\s*;", re.M)
HOST_DEF = re.compile(r"^define (?:[a-z_0-9]+ )*?(.*?) @\"?(xdg_[^\"(]+)\"?\((.*?)\)[^)]*$")
HOST_DATA = re.compile(r"^@\"?(xdg_[^\" ]+)\"? = (?:[a-z_]+ )*global i32\b")
HOST_DECL = re.compile(r"^declare (?:[a-z_0-9]+ )*?(.*?) @\"?(xdg_[^\"(]+)\"?\((.*?)\)[^)]*$")
HOST_EXTERN_DATA = re.compile(r"^@\"?(xdg_[^\" ]+)\"? = external (?:[a-z_]+ )*global ([^\s,]+)")


RETAIL_SYMBOL = re.compile(r"^(\S+) = \.\w+:0x([0-9A-Fa-f]+); // type:(function|object)(?: size:0x([0-9A-Fa-f]+))?(.*)$")


def retail_symbol_table(builder: GuestBuilder, args, out: Path, host_funcs: dict, host_data: set) -> int:
    """Writes retail_symbols.ll: main.dol addresses of the game's global symbols, each
    with the port's definition, so REL modules (common.rel) can be relocated.

    Data entries point at the i32 holder of the object's guest address, functions at
    the host function (the runtime turns it into a call token). A retail symbol is
    listed only when it names exactly one port definition of the same kind.
    """
    defs = json.loads((out / "definitions.json").read_text())
    for name, sig in host_funcs.items():
        defs.setdefault(name, sig)
    for name in host_data:
        defs.setdefault(name, "")
    # Hook originals and exported statics have no retail name of their own; a retail
    # reference to a wrapped function reaches the host wrapper (in host_funcs).
    defs = {n: s for n, s in defs.items() if "$xd_" not in n and not n.startswith("xdg_xd_")}
    retail = []
    for line in (builder.decomp / "config/GXXE01/symbols.txt").read_text().splitlines():
        m = RETAIL_SYMBOL.match(line)
        if m and "scope:local" not in m.group(5):
            retail.append((int(m.group(2), 16), int(m.group(4) or "0", 16), m.group(3) == "function", m.group(1)))
    names = sorted(set(defs) | {f"xdg_{r[3]}" for r in retail})
    canon = port_link.canonical(names, llvm_tool(args, "llvm-cxxfilt"))
    by_text = defaultdict(list)
    for d in defs:
        by_text[canon[d][1]].append(d)
    entries, seen = [], set()
    for address, size, is_fn, name in sorted(retail):
        target = f"xdg_{name}"
        if target not in defs:
            cands = by_text.get(canon[target][1], [])
            if len(cands) != 1:
                continue
            target = cands[0]
        if bool(defs[target]) != is_fn or address in seen:
            continue
        seen.add(address)
        entries.append((address, size, is_fn, target))
    ir = ["; Generated by scripts/port_guest.py link from the decomp's symbols.txt.",
          "%xd.retail = type { i32, i32, i32, ptr }"]
    for target in sorted({e[3] for e in entries}):
        if defs[target]:
            ir.append(f'declare void @"{target}"()')
        else:
            ir.append(f'@"{target}" = external global i32')
    rows = ", ".join(f'%xd.retail {{ i32 {a}, i32 {s}, i32 {int(f)}, ptr @"{t}" }}' for a, s, f, t in entries)
    ir.append(f"@xd_retail_symbols = constant [{len(entries)} x %xd.retail] [{rows}]")
    ir.append(f"@xd_retail_symbol_count = constant i32 {len(entries)}")
    write_lf(out / "retail_symbols.ll", "\n".join(ir) + "\n")
    return len(entries)


def zero_return(ret: str) -> str:
    t = ret.split()[-1]
    if t == "void":
        return "ret void"
    if t in ("float", "double"):
        return f"ret {t} 0.0"
    return f"ret {t} 0"


# Host functions that implement variadic guest functions take the xdlower
# overflow area as their last parameter.
HOST_VARIADIC = {"OSReport"}


def host_token(text: str) -> str:
    """'i8 noundef zeroext' -> 'i8z' (xdlower signature token)."""
    words = [w for w in text.split() if w not in ("noundef", "returned", "inreg")]
    ext = "z" if "zeroext" in words else "s" if "signext" in words else ""
    types = [w for w in words if w not in ("zeroext", "signext")]
    if len(types) != 1 or not re.fullmatch(r"void|float|double|i\d+", types[0]):
        raise ValueError(f"host signature type {text!r} (guest values must be integers or floats)")
    return types[0] + (ext if types[0].startswith("i") else "")


def windows_kits(args) -> tuple[list[str], list[str]]:
    """Include and library directories of the MSVC toolset and Windows SDK used to
    cross-compile host code for x86_64-pc-windows-msvc."""
    msvc, sdk = args.msvc, args.winsdk
    if not msvc or not sdk:
        raise SystemExit("--host-triple *-windows-msvc needs --msvc and --winsdk")
    version = sorted(d.name for d in (sdk / "Include").iterdir() if d.name[:3] == "10.")[-1]
    includes = [msvc / "include", *(sdk / "Include" / version / d for d in ("ucrt", "um", "shared"))]
    libs = [msvc / "lib/x64", *(sdk / "Lib" / version / d / "x64" for d in ("ucrt", "um"))]
    return [str(i) for i in includes], [str(l) for l in libs]


def host_target_flags(args) -> list[str]:
    """Clang flags selecting the host target: empty for the native host, else the
    cross triple and, for MSVC targets, the toolset and SDK headers."""
    if not getattr(args, "host_triple", None):
        return []
    flags = [f"--target={args.host_triple}"]
    if args.host_triple.endswith("-windows-msvc"):
        includes, _ = windows_kits(args)
        flags += ["-fms-compatibility", "-fms-extensions", *MSVC_STL_FLAGS, "-DNOMINMAX", *(f"-isystem{i}" for i in includes)]
    return flags


def is_windows_target(args) -> bool:
    return bool(getattr(args, "host_triple", None)) and "windows" in args.host_triple


def link(builder: GuestBuilder, args) -> int:
    """Links the game's guest objects with the host platform layer into xd-native."""
    out = builder.out / "link"
    clangxx = args.clang + "++" if not args.clang.endswith("++") else args.clang
    target = host_target_flags(args)
    debug = ["-gcodeview"] if is_windows_target(args) else ["-g"]

    # Host objects, and the guest symbols they define with their exact host signatures.
    hostdir = out / "host"
    hostdir.mkdir(parents=True, exist_ok=True)
    hooks_include = f"-I{builder.hooks_include}"  # xd_hooks.h, generated from the hook manifest

    def compile_host(src: Path):
        obj, ll = hostdir / (src.stem + ".o"), hostdir / (src.stem + ".ll")
        for cmd in ([clangxx, *target, *HOST_CXXFLAGS, hooks_include, *debug, "-c", str(src), "-o", str(obj)],
                    [clangxx, *target, *HOST_CXXFLAGS, hooks_include, "-S", "-emit-llvm", "-g0", str(src), "-o",
                     str(ll)]):
            step = subprocess.run(cmd, capture_output=True, text=True, errors="replace")
            if step.returncode:
                return src, None, step.stderr
        return src, obj, ll.read_text()

    with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
        compiled = list(pool.map(compile_host, HOST_SOURCES))
    host_objs, host_funcs, host_data = [], {}, set()
    for src, obj, text in compiled:
        if obj is None:
            print(f"{src}: host compile failed\n{text}", file=sys.stderr)
            return 1
        host_objs.append(obj)
        for line in text.splitlines():
            if " external " in line:
                continue
            m = HOST_DEF.match(line)
            if m:
                ret, name, params = m.groups()
                ret = " ".join(w for w in ret.split() if w not in LINKAGE_WORDS)
                params = re.sub(r" %[\w.]+", "", params)
                host_funcs[name] = f"{ret} ({params})"
                continue
            d = HOST_DATA.match(line)
            if d:
                host_data.add(d.group(1))

    tokens, problems = {}, []
    for name, sig in host_funcs.items():
        try:
            (rt, rext), params = port_link.parse_signature(sig)
            ret = host_token(f"{rt} {rext}")
            ps = [host_token(f"{t} {e}") for t, e in params]
        except ValueError as e:
            problems.append(f"{name[4:]}: {e}")
            continue
        if name[4:] in HOST_VARIADIC:
            ps = ps[:-1] + ["..."]
        tokens[name[4:]] = f"{ret}\t{','.join(ps)}"
    builder.host_signatures = tokens
    builder.host_data = {n[4:] for n in host_data}
    rc = link_check(builder, args)
    if rc:
        return rc
    report = json.loads((out / "imports.json").read_text())
    imports = report["guest_imports"]

    # Every host definition of a guest import must match the lowered call exactly,
    # extension attributes included.
    for name, sig in sorted(host_funcs.items()):
        if name not in imports:
            continue
        want = imports[name]["signature"]
        if not want:
            problems.append(f"{name[4:]}: guest data, host defines a function")
            continue
        try:
            same = port_link.parse_signature(want) == port_link.parse_signature(sig)
        except ValueError as e:
            problems.append(f"{name[4:]}: {e}")
            continue
        if not same:
            problems.append(f"{name[4:]}: guest calls {want}, host defines {sig}")

    # Every hook of the manifest must be defined by the host (never stubbed), with the
    # exact signature of the function it wraps or the callee it replaces, as every
    # unit declares it.
    for name, hook in sorted(report["hooks"]["host_definitions"].items()):
        if name not in host_funcs:
            problems.append(f"hook {hook['rule']}: the host does not define XDH_{hook['alias']} ({name})")
            continue
        try:
            have = port_link.parse_signature(host_funcs[name])
            wants = {"definition": hook["signature"], **hook["declarations"]}
            bad = {k: w for k, w in wants.items() if port_link.parse_signature(w) != have}
        except ValueError as e:
            problems.append(f"hook {hook['rule']}: {e}")
            continue
        for where, want in sorted(bad.items()):
            problems.append(f"hook {hook['rule']}: {where} has {want}, host defines {host_funcs[name]}")

    # Linker-script symbols: addresses inside the decomp's packed command storage.
    lcf = (builder.decomp / "config/GXXE01/module/ldscript.lcf").read_text()
    lcf_symbols = {f"xdg_{n}": (f"xdg_{base}", int(off, 0)) for n, base, off in LCF_SYMBOL.findall(lcf)}
    fixups = ["// Generated by scripts/port_guest.py link from the decomp's ldscript.lcf.", "#include <stdint.h>",
              "void xd_host_data_init(void);"]
    body = ["void xd_link_fixups(void)", "{", "    xd_host_data_init();"]
    for base in sorted({b for n, (b, _) in lcf_symbols.items() if n in imports}):
        fixups.append(f"extern uint32_t {base};")
    for name, (base, off) in sorted(lcf_symbols.items()):
        if name in imports:
            fixups.append(f"uint32_t {name};")
            body.append(f"    {name} = {base} + 0x{off:x}u;")
    write_lf(out / "fixups.c", "\n".join(fixups + [""] + body + ["}", ""]))

    # Host-to-guest declarations: every xdg_ function the host declares by hand must
    # match its definition exactly (guest, bridge thunk or another host file), and
    # every xdg_ variable it declares must be guest or host data.
    guest_defs = json.loads((out / "definitions.json").read_text())
    data_names = ({n for n, s in guest_defs.items() if not s} | host_data | set(lcf_symbols)
                  | set(report["data_aliases"]))
    checked, declared_problems = 0, []
    for src, _, text in compiled:
        for line in text.splitlines():
            d = HOST_EXTERN_DATA.match(line)
            if d:
                checked += 1
                if d.group(2) != "i32":
                    declared_problems.append(f"{src.name}: declares {d.group(1)} as {d.group(2)}; "
                                             f"a guest variable is its i32 guest address holder")
                elif d.group(1) not in data_names:
                    declared_problems.append(f"{src.name}: declares {d.group(1)} as data; "
                                             f"no guest unit or host file defines that data")
                continue
            m = HOST_DECL.match(line)
            if not m:
                continue
            ret, name, params = m.groups()
            ret = " ".join(w for w in ret.split() if w not in LINKAGE_WORDS)
            sig = f"{ret} ({params})"
            checked += 1
            want = host_funcs.get(name) or guest_defs.get(name) or report["bridged_signatures"].get(name)
            if not want:
                what = "guest data" if name in data_names else "nothing defines it"
                declared_problems.append(f"{src.name}: declares function {name}: {what}")
                continue
            try:
                same = port_link.parse_signature(want) == port_link.parse_signature(sig)
            except ValueError:  # variadic: the texts must agree
                same = want == sig
            if not same and is_windows_target(args):
                # The Microsoft x64 ABI leaves the upper bits of a narrow integer return
                # unspecified, so Clang omits zeroext/signext on host declarations. A
                # declaration without an extension the definition performs is exact;
                # one that assumes an extension the definition lacks still fails.
                def plain(s):
                    return " ".join(w for w in s.replace("(", " ( ").split() if w not in ("zeroext", "signext"))
                host_ext = {w for w in sig.replace("(", " ( ").split() if w in ("zeroext", "signext")}
                same = not host_ext and plain(sig) == plain(want)
            if not same:
                declared_problems.append(f"{src.name}: declares {name} as {sig}; it is defined as {want}")
    write_lf(
        out / "host_declarations.txt",
        f"{checked} host declarations of guest symbols checked, {len(declared_problems)} problems\n" +
        "".join(f"{p}\n" for p in declared_problems))
    print(f"host declarations of guest symbols: {checked} checked, {len(declared_problems)} problems")
    problems += [f"host declaration: {p}" for p in declared_problems]

    # Stubs for the remaining functions; missing data is an error.
    stubs = ["; Generated by scripts/port_guest.py link: guest imports the host does not implement yet.",
             "declare void @xd_host_stub(ptr)"]
    stubbed, missing_data = [], []
    for name, info in sorted(imports.items()):
        if name in host_funcs or name in host_data or name in lcf_symbols:
            continue
        sig = info["signature"]
        if not sig:
            missing_data.append(name[4:])
            continue
        m = port_link.SIG.match(sig)
        ret, params = m.group("ret"), m.group("params")
        label = name[4:]
        stubs.append(f'@.name.{len(stubbed)} = private unnamed_addr constant [{len(label) + 1} x i8] c"{label}\\00"')
        stubs.append(f"define {ret} @\"{name}\"({params}) {{\n  call void @xd_host_stub(ptr @.name.{len(stubbed)})\n"
                     f"  {zero_return(ret)}\n}}")
        stubbed.append(label)
    write_lf(out / "stubs.ll", guest_cc_ir("\n".join(stubs) + "\n", args))
    problems += [f"{n}: guest data with no host definition" for n in missing_data]
    if problems:
        for p in problems:
            print(f"link: {p}", file=sys.stderr)
        return 1

    retail_count = retail_symbol_table(builder, args, out, host_funcs, host_data)
    generated = []
    for src in (out / "bridge.ll", out / "stubs.ll", out / "fixups.c", out / "retail_symbols.ll"):
        obj = out / (src.name + ".o")
        subprocess.run([args.clang, *target, "-O2", "-c", "-w", str(src), "-o", str(obj)], check=True)
        generated.append(obj)
    guest_objs = [builder.stem(u).with_suffix(".o") for u in game_units(builder)]
    aliases = [l for l in (out / "aliases.txt").read_text().splitlines() if l]
    rsp = out / "link.rsp"
    objs = [*guest_objs, *generated, *host_objs]
    if is_windows_target(args):
        # MSVC link.exe, run through WSL interop when cross-building from Linux.
        exe = builder.out / "xd-native.exe"
        _, libdirs = windows_kits(args)
        win = (lambda p: subprocess.run(["wslpath", "-w", str(p)], capture_output=True, text=True,
                                        check=True).stdout.strip()) if shutil.which("wslpath") else str
        lines = ["/NOLOGO", "/DEBUG", "/INCREMENTAL:NO", "/SUBSYSTEM:CONSOLE", "/STACK:0x800000",
                 f'/OUT:"{win(exe)}"', *(f'/LIBPATH:"{win(d)}"' for d in libdirs),
                 *(f"/ALTERNATENAME:{a}" for a in aliases),
                 "msvcrt.lib", "vcruntime.lib", "ucrt.lib", "kernel32.lib", "user32.lib", "onecore.lib",
                 *(f'"{win(o)}"' for o in objs)]
        # link.exe reads UTF-8 only after a byte order mark.
        write_lf(rsp, "\ufeff" + "\n".join(lines) + "\n")
        cmd = [str(args.msvc / "bin/Hostx64/x64/link.exe"), f"@{win(rsp)}"]
    elif sys.platform == "darwin":
        # Native macOS build with the system linker (ld64): aliases are -alias pairs
        # of Mach-O names, which carry a leading underscore.
        write_lf(rsp, "\n".join(f'"{o}"' for o in objs) + "\n")
        exe = builder.out / "xd-native"
        alias_flags = []
        for line in aliases:
            alias, target_name = line.split("=", 1)
            alias_flags += ["-Wl,-alias", f"-Wl,_{target_name}", f"-Wl,_{alias}"]
        cmd = [clangxx, "-g", f"@{rsp}", *alias_flags, "-o", str(exe)]
    else:
        write_lf(rsp, "\n".join(f'"{o}"' for o in objs) + "\n")
        exe = builder.out / "xd-native"
        lld = args.llvm / "bin" / "ld.lld"
        cmd = [clangxx, *([f"-fuse-ld={lld}"] if lld.exists() else []), "-g", f"@{rsp}",
               *(f"-Wl,--defsym={a}" for a in aliases), "-lpthread", "-o", str(exe)]
    step = subprocess.run(cmd, capture_output=True, text=True, errors="replace")
    if step.returncode:
        print((step.stdout + step.stderr)[-20000:], file=sys.stderr)
        return 1
    print(f"linked {exe}: {len(guest_objs)} guest units, {len(host_funcs)} host functions, "
          f"{len(lcf_symbols)} linker-script symbols, {retail_count} retail symbols, {len(stubbed)} stubbed imports")
    write_lf(out / "stubbed.txt", "\n".join(stubbed) + "\n")
    return 0


def host_cxx(args) -> list[str]:
    """Compiler for the check programs: --cxx, or on Windows the LLVM Clang with Visual C++."""
    return [args.clang + "++", *MSVC_STL_FLAGS] if sys.platform == "win32" else [args.cxx]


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
    exe = builder.out / ("archive_probe_guest" + port_toolchain.EXE)
    subprocess.run([*host_cxx(args), "-std=c++20", "-O2", "-Wall", "-Wextra",
                    f"-I{ROOT / 'port/include'}", f"-I{ROOT / 'port/tools'}",
                    str(ROOT / "port/tools/archive_probe.cpp"), str(ROOT / "port/tools/archive_probe_guest_host.cpp"),
                    str(ROOT / "port/src/guest_runtime.cpp"), *objects, "-o", str(exe)], check=True)
    return subprocess.run([str(exe), str(args.extracted / "files")]).returncode


SELFTEST_UNITS = (("lower_cases", "tests/guest/lower_cases.c", False),
                  ("lower_cases2", "tests/guest/lower_cases2.cpp", True),
                  ("lower_cases3", "tests/guest/lower_cases3.c", False))
# Units xdlower must refuse, and the text its error must contain (with the function name).
SELFTEST_FAILURES = (("lower_fail_asm", "tests/guest/lower_fail_asm.c", "inline asm", "guest_unknown_asm"),
                     ("lower_fail_atomic", "tests/guest/lower_fail_atomic.c", "atomic", "guest_atomic"),
                     ("lower_fail_return", "tests/guest/lower_fail_return.c", "undefined value",
                      "guest_missing_return"),
                     ("lower_fail_return_cxx", "tests/guest/lower_fail_return_cxx.cpp", "undefined value",
                      "guest_missing_return_cxx"),
                     # A hook rule naming a symbol its unit does not define (with this manifest).
                     ("lower_fail_hook_missing", "tests/guest/lower_fail_hook_missing.c", "no function",
                      "guest_hook_mispelled", "tests/guest/hooks_fail.txt"))


def selftest(builder: GuestBuilder, args) -> int:
    """Disc-free check of the lowering against the PowerPC data model.

    Runs the same two passes as a port build: definitions from every unit are
    merged into a signature map that the second pass adapts calls against.
    """
    builder.set_hooks(SELFTEST_HOOKS)
    merged: dict[str, str] = {}
    for name, source, is_cxx in SELFTEST_UNITS:
        stage, message = builder.compile_guest(name, ROOT / source, [], [], is_cxx, "-fsigned-char")
        if stage == "ok":
            stage, message = builder.definitions(name)
        if stage != "ok":
            print(f"{source}: {stage} failed\n{message}", file=sys.stderr)
            return 1
        for symbol, sig, _ in parse_definitions(message):
            if sig is None:
                continue
            if merged.setdefault(symbol, sig) != sig:
                print(f"{source}: definition signatures differ for {symbol}: {merged[symbol]} / {sig}",
                      file=sys.stderr)
                return 1
    builder.signatures = builder.out / "signatures.tsv"
    write_lf(builder.signatures, "".join(f"{n}\t{sg}\n" for n, sg in sorted(merged.items())))
    objects = []
    for name, source, _ in SELFTEST_UNITS:
        stage, obj, message = builder.lower(name)
        if stage != "ok":
            print(f"{source}: {stage} failed\n{message}", file=sys.stderr)
            return 1
        objects.append(str(obj))
    # Every hook rule applied in exactly one unit; a rule that matches nothing fails by name.
    reports = builder.hook_reports([u for u, _, _ in SELFTEST_UNITS])
    problems = check_hook_reports(builder.hook_rules, reports)
    typo = HookRule(99, "wrap hook_targt sel_typo", "wrap", "", "hook_targt", "", "sel_typo")
    typo_problems = check_hook_reports([typo], reports)
    if problems or len(typo_problems) != 1 or "hook_targt" not in typo_problems[0] or \
            "matched no unit" not in typo_problems[0]:
        print(f"hook reports: {problems or typo_problems}", file=sys.stderr)
        return 1
    # The redirect's caller was inlined by -O2, and the redirect went with it.
    ppc = subprocess.run([llvm_tool(args, "llvm-dis"), str(builder.stem("lower_cases3").with_suffix(".ppc.bc")),
                          "-o", "-"], capture_output=True, text=True, check=True).stdout
    if re.search(r"^define .*@redirect_caller\(", ppc, re.M) or '@"xd_hook$sel_redirect"()' not in ppc:
        print("hooks: redirect_caller was not inlined with its redirected call", file=sys.stderr)
        return 1
    for name, source, expected, function, *manifest in SELFTEST_FAILURES:
        if manifest:
            builder.set_hooks(ROOT / manifest[0])
        stage, message = builder.compile_guest(name, ROOT / source, [], [], source.endswith(".cpp"), "-fsigned-char")
        builder.set_hooks(SELFTEST_HOOKS)
        if stage == "ok":
            stage, _, message = builder.lower(name)
        elif stage != "lower":
            print(f"{source}: {stage} failed\n{message}", file=sys.stderr)
            return 1
        if stage != "lower" or expected not in message or function not in message:
            print(f"{source}: expected xdlower to refuse with '{expected}' in {function}; got {stage}: {message}",
                  file=sys.stderr)
            return 1
    # COFF hosts (Windows): MSVC link.exe cannot merge weak definitions, so every
    # mergeable copy (the units' shared `twice_hint`) must sit in its own comdat.
    triple, layout = host_target(args.clang, builder.out / "tools-coff", ["--target=x86_64-pc-windows-msvc"])
    weak, cc_wrong, cc_calls = [], [], 0
    for name, source, _ in SELFTEST_UNITS:
        stem = builder.stem(name)
        bc, ll = stem.with_suffix(".coff.bc"), stem.with_suffix(".coff.ll")
        step = subprocess.run([str(builder.xdlower), str(stem.with_suffix(".ppc.bc")), "-o", str(bc), "-triple", triple,
                               "-datalayout", layout, "-module-id", name, "-signatures", str(builder.signatures)],
                              capture_output=True, text=True, errors="replace")
        if step.returncode:
            print(f"{source}: COFF lowering failed\n{step.stderr}", file=sys.stderr)
            return 1
        subprocess.run([llvm_tool(args, "llvm-dis"), str(bc), "-o", str(ll)], check=True)
        weak += [l for l in ll.read_text().splitlines()
                 if re.match(r"^(define|@\S+ =) (dso_local )?(weak|weak_odr|linkonce|linkonce_odr) ", l)]
        # Windows x86-64: guest functions, calls to them and indirect calls use the
        # System V convention (xdlower guestCallingConvention); runtime calls do not.
        for line in ll.read_text().splitlines():
            s = line.strip()
            guest = re.search(r'@"?xdg_', s.split("(")[0])
            if re.match(r"^(define|declare) ", s) and guest and GUEST_CC not in s.split("@")[0]:
                cc_wrong.append(f"{name}: {s[:120]}")
            elif re.search(r"\bcall ", s):
                callee = s.split("call ", 1)[1].split("(")[0]
                indirect = re.search(r"%\S+$", callee.strip()) is not None
                has_cc = callee.startswith(GUEST_CC)
                if (("@xdg_" in callee or '@"xdg_' in callee or indirect) and not s.split("call ", 1)[1].startswith("void asm")
                        and not has_cc) or ("@xd_" in callee and has_cc):
                    cc_wrong.append(f"{name}: {s[:120]}")
                cc_calls += int(has_cc)
    if cc_wrong or not cc_calls:
        print(f"COFF lowering: guest calling convention wrong: {cc_wrong[:5] or 'no System V calls'}", file=sys.stderr)
        return 1
    bare = [l for l in weak if " comdat" not in l]
    if not any("twice_hint" in l for l in weak) or bare:
        print(f"COFF lowering: weak definitions without comdats: {bare or 'twice_hint not weak'}", file=sys.stderr)
        return 1
    # A copy whose name has a strong definition elsewhere (-strong) is not emitted.
    strong = builder.out / "strong-test.txt"
    write_lf(strong, "twice_hint\n")
    stem = builder.stem("lower_cases")
    bc, ll = stem.with_suffix(".strong.bc"), stem.with_suffix(".strong.ll")
    subprocess.run([str(builder.xdlower), str(stem.with_suffix(".ppc.bc")), "-o", str(bc), "-triple", triple,
                    "-datalayout", layout, "-module-id", "lower_cases", "-signatures", str(builder.signatures),
                    "-strong", str(strong)], check=True)
    subprocess.run([llvm_tool(args, "llvm-dis"), str(bc), "-o", str(ll)], check=True)
    text = ll.read_text()
    if not re.search(r"^define available_externally .*@xdg_twice_hint\(", text, re.M) or \
            re.search(r"^\$xdg_twice_hint = comdat", text, re.M):
        print("COFF lowering: -strong did not drop the weak copy of twice_hint", file=sys.stderr)
        return 1
    # Hook names on COFF: originals and exported statics are strong external symbols
    # (no comdat), wrappers are undefined imports, with -strong as in a Windows build.
    stem = builder.stem("lower_cases3")
    write_lf(strong, "".join(f"{n}\n" for n, _, _ in parse_definitions(stem.with_suffix(".defs.txt").read_text())))
    bc, obj = stem.with_suffix(".coff-hooks.bc"), stem.with_suffix(".coff-hooks.obj")
    subprocess.run([str(builder.xdlower), str(stem.with_suffix(".ppc.bc")), "-o", str(bc), "-triple", triple,
                    "-datalayout", layout, "-module-id", "lower_cases3", "-signatures", str(builder.signatures),
                    "-strong", str(strong)], check=True)
    subprocess.run([args.clang, f"--target={triple}", "-O2", "-c", "-w", str(bc), "-o", str(obj)], check=True)
    nm = subprocess.run([llvm_tool(args, "llvm-nm"), "-P", str(obj)], capture_output=True, text=True,
                        check=True).stdout
    symbols = {l.split()[0]: l.split()[1] for l in nm.splitlines() if len(l.split()) > 1}
    want = {"xdg_hook_target$xd_orig": "T", "xdg_xd_orig$sel_static": "T", "xdg_xd_data$sel_export": "B",
            "xdg_hook_target": "U", "xdg_xd_hook$sel_static": "U", "xdg_xd_hook$sel_redirect": "U"}
    wrong = {n: symbols.get(n) for n, k in want.items() if symbols.get(n) != k}
    if wrong:
        print(f"COFF lowering: hook symbols {wrong}, expected {want}", file=sys.stderr)
        return 1
    exe = builder.out / ("lower_test" + port_toolchain.EXE)
    subprocess.run([*host_cxx(args), "-std=c++17", "-O2", "-Wall", "-Wextra", f"-I{ROOT / 'port/include'}",
                    f"-I{builder.hooks_include}",
                    str(ROOT / "tests/guest/lower_test.cpp"), str(ROOT / "port/src/guest_runtime.cpp"), *objects,
                    "-o", str(exe)], check=True)
    return subprocess.run([str(exe)]).returncode


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("command", choices=("census", "probe", "selftest", "link-check", "link"))
    parser.add_argument("--decomp", type=Path,
                        help="decomp tree (default: the pinned submodule with the guest patch series, "
                             "materialized by port_tree.py)")
    parser.add_argument("--extracted", type=Path, default=ROOT / "extracted/GXXE01")
    parser.add_argument("--out", type=Path, default=ROOT / ("build/port/guest-win" if sys.platform == "win32" else "build/port/guest"))
    parser.add_argument("--clang", default=os.environ.get("XD_CLANG"),
                        help="default: the Clang of --llvm, else clang on PATH")
    parser.add_argument("--llvm", type=Path, help="LLVM prefix with include/llvm and the LLVM libraries "
                                                   "(default: port_toolchain.py)")
    parser.add_argument("--cxx", default=os.environ.get("CXX", "g++"))
    parser.add_argument("--jobs", type=int, default=os.cpu_count() or 4)
    parser.add_argument("--only", help="regex selecting unit names (census)")
    parser.add_argument("--reuse", action="store_true", help="link-check/link: use existing guest objects without rebuilding")
    parser.add_argument("--progress", action="store_true", help="print a numbered line for each finished unit")
    parser.add_argument("--host-triple", help="cross-build host code for this target (e.g. x86_64-pc-windows-msvc); "
                                              "use a separate --out")
    parser.add_argument("--hooks", type=Path, default=HOOKS_MANIFEST,
                        help="hook manifest applied by every prepare step (default: port/hooks.txt)")
    parser.add_argument("--msvc", type=Path, help="MSVC toolset directory (VC/Tools/MSVC/<version>) for windows-msvc")
    parser.add_argument("--winsdk", type=Path, help="Windows SDK root (Windows Kits/10) for windows-msvc")
    args = parser.parse_args()
    args.dol = args.extracted / "sys/main.dol"

    needs_disc = args.command != "selftest"
    if needs_disc and (not args.dol.exists() or port_census.sha1(args.dol) != port_census.RETAIL_SHA1):
        print(f"{args.dol} is missing or is not retail GXXE01", file=sys.stderr)
        return 2
    if args.llvm is None:
        args.llvm = port_toolchain.llvm()
        if args.llvm is None:
            print("LLVM 18 with development files not found; run setup (it downloads a copy) or set --llvm / XD_LLVM",
                  file=sys.stderr)
            return 2
    if args.clang is None:
        clang = args.llvm / "bin" / ("clang" + port_toolchain.EXE)
        args.clang = str(args.llvm / "bin/clang") if clang.exists() else "clang"
    if sys.platform == "win32" and args.command != "selftest":
        args.host_triple = args.host_triple or "x86_64-pc-windows-msvc"
        if not (args.msvc and args.winsdk):
            kits = port_toolchain.windows()
            if not kits:
                print("Visual C++ and the Windows SDK were not found: install the Visual Studio Build Tools with "
                      "'Desktop development with C++'", file=sys.stderr)
                return 2
            args.msvc, args.winsdk = args.msvc or kits[0], args.winsdk or kits[1]
    if args.command == "selftest":
        return selftest(GuestBuilder(args, args.out.resolve() / "selftest"), args)
    if args.decomp is None:
        import port_tree
        args.decomp = port_tree.materialize(*reversed(port_tree.SERIES["guest"]))
    decomp = args.decomp.resolve()
    if not (decomp / "configure.py").exists():
        print(f"decomp not found at {decomp}", file=sys.stderr)
        return 2
    builder = GuestBuilder(args, args.out.resolve(), decomp)
    if args.command == "link-check":
        return link_check(builder, args)
    if args.command == "link":
        return link(builder, args)
    return census(builder, args) if args.command == "census" else probe(builder, args)


if __name__ == "__main__":
    sys.exit(main())
