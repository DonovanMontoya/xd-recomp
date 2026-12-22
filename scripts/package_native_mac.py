#!/usr/bin/env python3
"""Wraps the native-only Galeforce launcher and the local native port build in a Mac app.

The app is for this Mac only: it points at this checkout's port build
(build/port/guest), extracted disc and profile (build/user/mac) by absolute path,
so it stops working if the checkout is moved or deleted. Build the port, its
renderer and frontend/launcher (into build/launcher-mac) first.
"""
import plistlib
import shlex
import shutil
import subprocess
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
LAUNCHER = ROOT / "build/launcher-mac"
PORT = ROOT / "build/port/guest"
APP = ROOT / "build/native-mac/Pokemon XD Native.app"
NAME = "Pokemon XD Native"

# First start only: 60 FPS and widescreen on, 3x resolution. The player changes them in the app.
SEED = "[Launcher]\nBackend = Native\nFramerate = 1\nWidescreen = True\nScale = 3\n"

SCRIPT = """#!/bin/sh
here="$(CDPATH= cd "$(dirname "$0")" && pwd)"
profile={profile}
mkdir -p "$profile/Logs"
[ -f "$profile/xd-settings.ini" ] || cp "$here/../Resources/defaults.ini" "$profile/xd-settings.ini"
cd {root} || exit 1
exec "$here/Galeforce" --user-dir "$profile" --game {game} --native {native} "$@" >> "$profile/Logs/settings.log" 2>&1
"""


def main() -> None:
    needed = [LAUNCHER / "Galeforce", LAUNCHER / "Sys", PORT / "xd-native", PORT / "libxdrender.dylib",
              ROOT / "extracted/GXXE01/sys/main.dol"]
    missing = [str(p) for p in needed if not p.exists()]
    if missing:
        raise SystemExit("missing: " + ", ".join(missing))
    shutil.rmtree(APP, ignore_errors=True)
    macos, resources = APP / "Contents/MacOS", APP / "Contents/Resources"
    macos.mkdir(parents=True)
    shutil.copy2(LAUNCHER / "Galeforce", macos / "Galeforce")
    shutil.copytree(LAUNCHER / "Sys", resources / "Sys")
    (resources / "defaults.ini").write_text(SEED)
    script = macos / "launch.sh"
    script.write_text(SCRIPT.format(profile=shlex.quote(str(ROOT / "build/user/mac")), root=shlex.quote(str(ROOT)),
                                    game=shlex.quote(str(ROOT / "extracted/GXXE01")),
                                    native=shlex.quote(str(PORT / "xd-native"))))
    script.chmod(0o755)
    subprocess.run(["clang", "-O2", str(ROOT / "scripts/mac_launcher.c"), "-o", str(macos / NAME)], check=True)
    with (APP / "Contents/Info.plist").open("wb") as f:
        plistlib.dump({"CFBundleIdentifier": "io.github.donovanmontoya.xd-native-local", "CFBundleName": NAME,
                       "CFBundleDisplayName": NAME, "CFBundleExecutable": NAME, "CFBundlePackageType": "APPL",
                       "CFBundleShortVersionString": "0.1", "CFBundleVersion": "1",
                       "NSHighResolutionCapable": True, "LSMinimumSystemVersion": "13.0"}, f)
    subprocess.run(["codesign", "--force", "--deep", "--sign", "-", str(APP)], check=True)
    print(APP)


if __name__ == "__main__":
    main()
