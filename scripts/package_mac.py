#!/usr/bin/env python3
"""Bundle a locally built macOS runtime and the owner's extracted disc."""

from pathlib import Path
import plistlib
import shutil
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
from version import settings_version

SETTINGS_VERSION = settings_version(ROOT)


def main():
    if sys.platform != "darwin":
        raise SystemExit("Build this application on the target Mac; Linux binaries cannot be bundled.")
    from xd import verify_game, module_path, RUNNER, RUNTIME
    verify_game()
    sources = [RUNNER, module_path(), RUNTIME / "build/xd-settings", RUNTIME / "build/xd-camera.dylib"]
    for source in sources:
        if not source.is_file():
            raise SystemExit(f"Missing {source}; run ./xd build first.")
        description = subprocess.check_output(["file", str(source)], text=True)
        if "Mach-O" not in description:
            raise SystemExit(f"Not a native Mac binary: {description.strip()}")
    expected_settings_version = f"XD Settings {SETTINGS_VERSION}"
    actual_settings_version = subprocess.check_output([str(RUNTIME / "build/xd-settings"), "--version"], text=True).strip()
    if actual_settings_version != expected_settings_version:
        raise SystemExit(f"Stale settings executable: {actual_settings_version!r}; expected {expected_settings_version!r}")
    destination = ROOT / "build/mac/Pokemon XD.app"
    if destination.exists():
        raise SystemExit(f"An application already exists at {destination}; move it aside before rebuilding.")
    contents = destination / "Contents"
    executable = contents / "MacOS"
    resources = contents / "Resources"
    executable.mkdir(parents=True)
    resources.mkdir()
    shutil.copy2(RUNNER, executable / "moderngekko-run")
    shutil.copy2(RUNTIME / "build/xd-settings", executable / "xd-settings")
    shutil.copy2(RUNTIME / "build/xd-camera.dylib", executable / "xd-camera.dylib")
    shutil.copy2(module_path(), resources / module_path().name)
    shutil.copytree(RUNTIME / "build/Sys", resources / "Sys")
    shutil.copytree(ROOT / "extracted/GXXE01", resources / "Game")
    shutil.copytree(ROOT / "config", resources / "Defaults")
    launcher = executable / "launch.sh"
    launcher.write_text('''#!/bin/sh
set -eu
xd_contents="$(CDPATH= cd "$(dirname "$0")/.." && pwd)"
xd_resources="$xd_contents/Resources"
xd_user_dir="$HOME/Library/Application Support/Pokemon XD Recomp"
mkdir -p "$xd_user_dir/GameSettings" "$xd_user_dir/Logs"
if [ ! -f "$xd_user_dir/config.ini" ]; then
    cp "$xd_resources/Defaults/config.ini" "$xd_user_dir/config.ini"
fi
if [ ! -f "$xd_user_dir/GameSettings/GXXE01.ini" ]; then
    cp "$xd_resources/Defaults/GXXE01.ini" "$xd_user_dir/GameSettings/GXXE01.ini"
fi
exec "$xd_contents/MacOS/xd-settings" \\
    --runner "$xd_contents/MacOS/moderngekko-run" \\
    --game "$xd_resources/Game" \\
    --module "$xd_resources/gGXXE01_recomp.dylib" \\
    --user-dir "$xd_user_dir" "$@" >> "$xd_user_dir/Logs/settings.log" 2>&1
''')
    launcher.chmod(0o755)
    subprocess.run(["xcrun", "clang", "-Os", "-mmacosx-version-min=11.0",
                    str(ROOT / "scripts/mac_launcher.c"), "-o", str(executable / "PokemonXD")],
                   check=True)
    with (contents / "Info.plist").open("wb") as output:
        plistlib.dump({
            "CFBundleIdentifier": "local.pokemon-xd-recomp",
            "CFBundleName": "Pokemon XD", "CFBundleDisplayName": "Pokémon XD",
            "CFBundleExecutable": "PokemonXD", "CFBundlePackageType": "APPL",
            "CFBundleShortVersionString": SETTINGS_VERSION, "CFBundleVersion": SETTINGS_VERSION,
            "LSMinimumSystemVersion": "11.0", "NSHighResolutionCapable": True,
        }, output)
    # This private application is built from the owner's disc and is not notarized.
    subprocess.run(["codesign", "--force", "--deep", "--sign", "-", str(destination)], check=True)
    print(destination)
    print("Private app containing your game data; do not redistribute.")


if __name__ == "__main__":
    main()
