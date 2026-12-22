#!/usr/bin/env python3
"""Finds the compilers a native port build needs, and downloads pinned LLVM 18 if none is installed.

  llvm()     an LLVM 18 prefix with Clang (PowerPC target), opt, llvm-nm and the development
             libraries: XD_LLVM, then an installed LLVM 18, then this project's own copy in
             .cache/setup-tools (setup downloads it from the LLVM project's GitHub release)
  windows()  the newest Visual C++ toolset and Windows SDK (Visual Studio or its Build Tools)
"""
from __future__ import annotations

import os
import platform
import re
import shutil
import subprocess
import sys
import tarfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
LLVM_VERSION = "18.1.8"
LLVM_URL = f"https://github.com/llvm/llvm-project/releases/download/llvmorg-{LLVM_VERSION}/"
# Official release packages: size and SHA-256. Linux uses its distribution's LLVM 18: the official
# build there comes from GCC 7, whose std::optional is passed differently from newer compilers', so
# xdlower built against it crashes.
LLVM_PACKAGES = {
    ("win32", "x86_64"): ("clang+llvm-18.1.8-x86_64-pc-windows-msvc.tar.xz", 981666720,
                          "22c5907db053026cc2a8ff96d21c0f642a90d24d66c23c6d28ee7b1d572b82e8"),
    ("darwin", "arm64"): ("clang+llvm-18.1.8-arm64-apple-macos11.tar.xz", 838639376,
                          "4573b7f25f46d2a9c8882993f091c52f416c83271db6f5b213c93f0bd0346a10"),
}
# The part of a package the port uses; the rest (about two thirds) is not unpacked.
LLVM_MEMBERS = re.compile(
    r"bin/(clang(\+\+|-18)?|opt|lld|ld\.lld|llvm-(nm|dis|cxxfilt|config))(\.exe)?$"
    r"|include/llvm(-c)?/|lib/clang/|lib/(lib)?LLVM[^/]*\.(a|lib)$")
EXE = ".exe" if sys.platform == "win32" else ""


def machine() -> str:
    name = platform.machine().lower()
    return {"amd64": "x86_64", "aarch64": "arm64"}.get(name, name)


def llvm_package():
    return LLVM_PACKAGES.get((sys.platform, machine()))


def private_llvm(root: Path = ROOT) -> Path:
    return root / ".cache/setup-tools" / f"llvm-{LLVM_VERSION}" / "toolchain"


def usable_llvm(prefix: Path) -> bool:
    """Clang 18, the tools and the development files, all under one prefix."""
    if not all((prefix / "bin" / (t + EXE)).exists() for t in ("clang", "clang++", "opt", "llvm-nm", "llvm-cxxfilt")):
        return False
    if not (prefix / "include/llvm/IR/Module.h").exists():
        return False
    try:
        version = subprocess.run([str(prefix / "bin/clang"), "--version"], capture_output=True, text=True).stdout
        targets = subprocess.run([str(prefix / "bin/clang"), "--print-targets"], capture_output=True, text=True).stdout
    except OSError:
        return False
    return bool(re.search(r"version 18\.", version)) and "ppc32" in targets


def llvm(root: Path = ROOT) -> Path | None:
    candidates = []
    if os.environ.get("XD_LLVM"):
        # An explicit choice is used as it is: its Clang may live elsewhere (XD_CLANG).
        return Path(os.environ["XD_LLVM"])
    candidates.append(private_llvm(root))
    if sys.platform == "darwin":
        candidates += [Path("/opt/homebrew/opt/llvm@18"), Path("/usr/local/opt/llvm@18")]
    elif sys.platform.startswith("linux"):
        candidates += [Path("/usr/lib/llvm-18"), Path("/usr/lib64/llvm18"), Path("/usr/lib/llvm18")]
    config = shutil.which("llvm-config-18") or shutil.which("llvm-config")
    if config:
        out = subprocess.run([config, "--prefix"], capture_output=True, text=True).stdout.strip()
        if out:
            candidates.append(Path(out))
    return next((c for c in candidates if usable_llvm(c)), None)


def unpack_llvm(archive: Path, target: Path, check=lambda: None) -> None:
    """Unpacks the used part of a verified package; target appears only when complete."""
    partial = target.with_name(target.name + ".partial")
    shutil.rmtree(partial, ignore_errors=True)
    partial.mkdir(parents=True)
    with tarfile.open(archive, "r|xz") as tar:
        for member in tar:
            check()
            _, _, member.name = member.name.partition("/")
            if member.name and not member.isdir() and LLVM_MEMBERS.match(member.name):
                tar.extract(member, partial, filter="data")
    shutil.rmtree(target, ignore_errors=True)
    partial.rename(target)


def newest(folder: Path) -> Path | None:
    def key(path):
        return [int(n) for n in re.findall(r"\d+", path.name)]
    found = [d for d in folder.iterdir() if d.is_dir() and d.name[:1].isdigit()] if folder.is_dir() else []
    return max(found, key=key, default=None)


def windows() -> tuple[Path, Path, Path] | None:
    """(Visual C++ toolset, Windows SDK root, vcvars64.bat), or None."""
    if sys.platform != "win32":
        return None
    x86 = Path(os.environ.get("ProgramFiles(x86)", r"C:\Program Files (x86)"))
    sdk = x86 / "Windows Kits/10"
    if not list((sdk / "Include").glob("10.*/um/windows.h")):
        return None
    vswhere = x86 / "Microsoft Visual Studio/Installer/vswhere.exe"
    if not vswhere.is_file():
        return None
    out = subprocess.run([str(vswhere), "-products", "*", "-sort", "-requires",
                          "Microsoft.VisualStudio.Component.VC.Tools.x86.x64", "-property", "installationPath"],
                         capture_output=True, text=True).stdout
    for line in out.splitlines():
        base = Path(line.strip()) / "VC"
        toolset = newest(base / "Tools/MSVC")
        vcvars = base / "Auxiliary/Build/vcvars64.bat"
        if toolset and (toolset / "bin/Hostx64/x64/link.exe").is_file() and vcvars.is_file():
            return toolset, sdk, vcvars
    return None


def windows_environment(vcvars: Path) -> dict[str, str]:
    """The environment vcvars64.bat sets up, for CMake builds with cl."""
    # cmd /s /c strips the outer quotes and keeps the inner ones.
    out = subprocess.run(f'cmd.exe /d /u /s /c ""{vcvars}" >nul && set"', capture_output=True).stdout.decode("utf-16-le", "replace")
    env = dict(line.split("=", 1) for line in out.splitlines() if "=" in line[1:])
    if not any(k.upper() == "VCTOOLSINSTALLDIR" for k in env):
        raise RuntimeError(f"Visual Studio's build environment could not be loaded from {vcvars}.")
    return env


if __name__ == "__main__":
    print("LLVM 18:", llvm() or "not found")
    if sys.platform == "win32":
        print("Visual C++, Windows SDK, vcvars64:", *(windows() or ("not found",)), sep="\n  ")
