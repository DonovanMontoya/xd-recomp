#!/usr/bin/env python3
"""Local GXXE01 recompilation and boot harness. No game data is distributed."""

import argparse
import configparser
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import time

ROOT = Path(__file__).resolve().parents[1]
GAME = ROOT / "extracted/GXXE01"
GENERATED = ROOT / "generated/GXXE01/generated"
RUNTIME = ROOT / "lib/ModernGekko"
CHASSIS = RUNTIME / "vendor/dolphin"
TRANSLATOR = ROOT / "lib/DolRecomp/build/dolrecomp"
MODULE_BUILD = ROOT / "build/module"
RUNNER = RUNTIME / "build/moderngekko-run"
DOL_SHA1 = "ff9e752ead9914af0b363ae6c831a34ccce189d2"


def run(*args):
    print("+", " ".join(map(str, args)), flush=True)
    subprocess.run(list(map(str, args)), cwd=ROOT, check=True)


def verify_game(game=GAME):
    dol = game / "sys/main.dol"
    if not dol.is_file():
        raise RuntimeError("Extract your retail USA disc first: ./xd extract --disc PATH --dtk PATH")
    digest = hashlib.sha1(dol.read_bytes()).hexdigest()
    if digest != DOL_SHA1:
        raise RuntimeError(f"Unsupported DOL SHA-1: {digest}; expected {DOL_SHA1}")
    boot = game / "sys/boot.bin"
    if not boot.is_file() or boot.read_bytes()[:6] != b"GXXE01":
        raise RuntimeError("Expected a full GXXE01 disc extraction, including sys/boot.bin")
    if not (game / "files").is_dir():
        raise RuntimeError("Disc extraction has no files directory")
    return dol


def module_path():
    suffix = ".dylib" if sys.platform == "darwin" else ".so"
    return MODULE_BUILD / f"gGXXE01_recomp{suffix}"


def translator(args):
    run("cmake", "-S", ROOT / "lib/DolRecomp", "-B", TRANSLATOR.parent,
        "-G", "Ninja", "-DCMAKE_BUILD_TYPE=Release", "-DBUILD_TESTING=ON",
        f"-DCMAKE_PROJECT_DolRecomp_INCLUDE={ROOT / 'frontend/codegen.cmake'}")
    run("cmake", "--build", TRANSLATOR.parent, "-j", args.jobs)


def translate(args):
    dol = verify_game()
    translator(args)
    # Invalidate generated code when either the input or translator changes.
    identity = hashlib.sha256(dol.read_bytes() + TRANSLATOR.read_bytes()).hexdigest()
    stamp = GENERATED / "xd-input.sha256"
    if stamp.is_file() and stamp.read_text().strip() == identity:
        print("Translation is current.")
        return
    run(TRANSLATOR, "--gamecube", f"-j{args.jobs}", dol, GENERATED.parent)
    shutil.copy2(dol, GENERATED / "main.dol")
    stamp.write_text(identity + "\n")


def module(args):
    translate(args)
    run("cmake", "-S", CHASSIS / "module-template", "-B", MODULE_BUILD,
        "-G", "Ninja", "-DGAME_ID=GXXE01", f"-DGENERATED_DIR={GENERATED}",
        f"-DGXRUNTIME_DIR={CHASSIS / 'GXRuntime'}",
        f"-DCMAKE_PROJECT_recompcore_module_INCLUDE={ROOT / 'frontend/module.cmake'}",
        f"-DRECOMPCORE_MODULE_OPT_LEVEL={args.opt}")
    run("cmake", "--build", MODULE_BUILD, "-j", args.jobs)


def runtime(args):
    sdk = ROOT / ".cache/sdk"
    options = [f"-DMODERNGEKKO_FRONTEND_SDK={sdk}"] if sdk.exists() else []
    if sys.platform == "darwin":
        # Metal is native to macOS; no Vulkan loader or MoltenVK is needed.
        options += ["-DENABLE_VULKAN=OFF", "-DUSE_BUNDLED_MOLTENVK=OFF"]
    if sdk.exists():
        # Some vendored targets (notably hidapi) do not inherit SDK includes.
        includes = [str(sdk / "usr/include"), str(sdk / "usr/include/x86_64-linux-gnu")]
        if os.environ.get("CPATH"):
            includes.append(os.environ["CPATH"])
        os.environ["CPATH"] = os.pathsep.join(includes)
    run("cmake", "-S", RUNTIME, "-B", RUNTIME / "build", "-G", "Ninja",
        "-DCMAKE_BUILD_TYPE=Release", "-DBUILD_TESTING=OFF",
        f"-DCMAKE_PROJECT_ModernGekko_INCLUDE={ROOT / 'frontend/target.cmake'}",
        "-DMODERNGEKKO_GAMECUBE_CONTROLLERS=ON", *options)
    run("cmake", "--build", RUNTIME / "build", "--target",
        "moderngekko-run", "moderngekko-module-info", "xd-settings", "-j", args.jobs)


def probe(args):
    verify_game()
    executable = ROOT / "build/native-probe"
    executable.parent.mkdir(parents=True, exist_ok=True)
    run(os.environ.get("CC", "cc"), "-std=c11", "-I", CHASSIS / "GXRuntime/include",
        "-I", CHASSIS / "Source/Core/Core/PowerPC/StaticRecomp",
        ROOT / "tests/native_probe.c", *(["-ldl"] if sys.platform.startswith("linux") else []),
        "-o", executable)
    run(executable, module_path())


def settings(args):
    launch_command(args)  # Verify local components and prepare the isolated profile.
    run(RUNTIME / "build/xd-settings", "--runner", RUNNER, "--game", GAME,
        "--module", module_path(), "--user-dir", ROOT / "build/user")


def app(args):
    run(sys.executable, ROOT / "scripts/package_mac.py")


def release(args):
    # Distributable launcher: no game data; players prepare their own disc on first launch.
    run(sys.executable, ROOT / "scripts/package_release.py")


def launch_command(args, automation=None):
    verify_game()
    frontend = ROOT / "build/user/config.ini"
    if not frontend.exists():
        frontend.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(ROOT / "config/config.ini", frontend)
    profile = ROOT / "build/user/GameSettings/GXXE01.ini"
    if not profile.exists():
        profile.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(ROOT / "config/GXXE01.ini", profile)
    environment_file = ROOT / "build/launch-env.json"
    if environment_file.is_file():
        settings = json.loads(environment_file.read_text())
        for key in ("VK_DRIVER_FILES", "LIBGL_ALWAYS_SOFTWARE", "__GLX_VENDOR_LIBRARY_NAME"):
            if key in settings:
                os.environ.setdefault(key, str(settings[key]))
    for path in (RUNNER, module_path()):
        if not path.is_file():
            raise RuntimeError(f"Missing {path}; run ./xd build first")
    preferences = configparser.ConfigParser()
    preferences.read(ROOT / "build/user/xd-settings.ini")
    selected_graphics = args.graphics or preferences.get(
        "Launcher", "Renderer", fallback="Metal" if sys.platform == "darwin" else "Vulkan")
    widescreen = preferences.getboolean("Launcher", "Widescreen", fallback=False)
    framerate = preferences.getint("Launcher", "Framerate", fallback=0) == 1
    os.environ["XD_60FPS"] = "1" if framerate else "0"
    os.environ["XD_WIDESCREEN"] = "1" if widescreen else "0"
    command = [str(RUNNER), "--game", str(GAME), "--module", str(module_path()),
               "--user-dir", str(ROOT / "build/user"), "--no-mods",
               "--title", "Pokémon XD recomp prototype", "--graphics", selected_graphics]
    for key, value in preferences.items("Enhancements") if preferences.has_section("Enhancements") else []:
        # ConfigParser lowercases keys; the native hook environment uses exact names.
        names={name.lower(): name for name in ("BattleSpeed","TextSpeed","SkipLogos","CameraDistance","CameraSensitivity","FreeCamera","UiScale","UiEdges","Music","Effects","Cries","ReduceFlashes","ReduceShake","HighContrast",
            "CatchRate","SnagRetry","PurifySpeed","HmForget","ExpRate","ExpShare","InfiniteItems",
            "KeepMoney","NoSpotEncounters","WalkThroughWalls")}
        if key in names: os.environ["XD_"+names[key]]=value
    live = ROOT / "build/user/Live"
    live.mkdir(parents=True, exist_ok=True)
    os.environ["XD_LIVE_DIR"] = str(live)
    camera = RUNTIME / ("build/xd-camera.dylib" if sys.platform == "darwin" else "build/xd-camera.so")
    if not camera.is_file():
        raise RuntimeError("Missing XD enhancement component; run ./xd runtime first")
    command += ["--mods", str(camera)]
    if args.headless:
        command += ["--headless"]
    if automation:
        command += ["--automation-dir", str(automation)]
    return command


def smoke(args):
    if args.seconds < 1:
        raise RuntimeError("Smoke duration must be positive")
    session = ROOT / "build/smoke" / time.strftime("%Y%m%d-%H%M%S")
    session.mkdir(parents=True)
    log = session / "runtime.log"
    screenshot = session / "screen.png"
    command = launch_command(args, session / "automation")
    if sys.platform.startswith("linux") and shutil.which("stdbuf"):
        command = ["stdbuf", "-oL", "-eL", *command]
    samples = []
    with log.open("w") as output:
        process = subprocess.Popen(command, cwd=ROOT, stdout=output, stderr=subprocess.STDOUT)
        try:
            deadline = time.monotonic() + args.seconds
            while time.monotonic() < deadline and process.poll() is None:
                status = session / "automation/status.txt"
                if status.is_file():
                    values = dict(line.split("=", 1) for line in status.read_text().splitlines()
                                  if "=" in line)
                    samples.append(values)
                time.sleep(0.5)
            if (args.screenshot and not args.headless and process.poll() is None
                    and (session / "automation/commands").is_dir()):
                request = session / "screenshot.tmp"
                request.write_text(f"command=screenshot\npath={screenshot}\n")
                request.rename(session / "automation/commands/900-screenshot.txt")
                deadline = time.monotonic() + 5
                while not screenshot.is_file() and process.poll() is None and time.monotonic() < deadline:
                    time.sleep(0.1)
        finally:
            if process.poll() is None:
                process.terminate()
                try:
                    process.wait(timeout=15)
                except subprocess.TimeoutExpired:
                    process.kill()
                    process.wait()
    text = log.read_text(errors="replace")
    counters = re.search(r"shutdown: native=(\d+) fallback=(\d+) native_exc=(\d+) "
                         r"hook_fb=(\d+) smc_failed=(\d+)", text)
    frames = [int(sample.get("frame_count", "0")) for sample in samples]
    result = {
        "log": str(log.relative_to(ROOT)), "exit_code": process.returncode,
        "native_dispatches": int(counters[1]) if counters else 0,
        "fallback_steps": int(counters[2]) if counters else None,
        "native_exceptions": int(counters[3]) if counters else None,
        "instruction_fallbacks": int(counters[4]) if counters else None,
        "smc_failed_chunks": int(counters[5]) if counters else None,
        "frames": max(frames, default=0), "samples": len(samples),
        "last_status": samples[-1] if samples else {},
        "screenshot": str(screenshot.relative_to(ROOT)) if screenshot.is_file() else None,
    }
    result["passed"] = (result["native_dispatches"] > 0 and result["frames"] > 1
                        and any(sample.get("booted") == "1" for sample in samples)
                        and process.returncode == 0)
    (session / "result.json").write_text(json.dumps(result, indent=2) + "\n")
    print(json.dumps(result, indent=2))
    if not result["passed"]:
        raise RuntimeError(f"Boot smoke check failed; inspect {log}")


def main():
    local_tools = ROOT / ".cache/tools-venv/bin"
    if local_tools.is_dir():
        os.environ["PATH"] = str(local_tools) + os.pathsep + os.environ["PATH"]
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--jobs", type=int, default=4)
    parser.add_argument("--opt", choices=("0", "1", "2", "3"), default="1")
    sub = parser.add_subparsers(dest="command", required=True)
    extract = sub.add_parser("extract", help="Extract and verify a local retail USA disc")
    extract.add_argument("--disc", type=Path, required=True)
    extract.add_argument("--dtk", default=os.environ.get("DTK", "dtk"))
    for command in ("translator", "translate", "module", "runtime", "build", "verify", "probe", "app", "release"):
        sub.add_parser(command)
    setup = sub.add_parser("setup", help="Open the setup page for the native port")
    setup.add_argument("--older", action="store_true", help="set up the older recompiled version instead")
    for command in ("run", "smoke", "settings"):
        launch = sub.add_parser(command)
        launch.add_argument("--graphics", default=None)
        launch.add_argument("--headless", action="store_true")
        if command == "run":
            launch.add_argument("--automation-dir", type=Path)
        if command == "smoke":
            launch.add_argument("--seconds", type=int, default=30)
            launch.add_argument("--screenshot", action="store_true")
    args = parser.parse_args()
    if args.jobs < 1:
        parser.error("--jobs must be positive")
    if args.command == "setup":
        run(sys.executable, ROOT / "scripts/setup.py", *(["--older"] if args.older else []))
    elif args.command == "extract":
        if GAME.exists():
            verify_game()
            print("Verified existing GXXE01 extraction; no files overwritten.")
        else:
            # A failed extraction stays in a temporary directory, never masquerading as ready.
            temporary = GAME.with_name("GXXE01.partial")
            if temporary.exists():
                raise RuntimeError(f"Incomplete extraction exists at {temporary}; inspect or remove it")
            dtk = str(Path(args.dtk).resolve()) if os.sep in args.dtk else args.dtk
            run(dtk, "disc", "extract", "-q", args.disc.expanduser().resolve(), temporary)
            verify_game(temporary)
            temporary.rename(GAME)
    elif args.command == "build":
        module(args)
        runtime(args)
    elif args.command == "verify":
        print(f"Verified GXXE01 DOL SHA-1: {hashlib.sha1(verify_game().read_bytes()).hexdigest()}")
    elif args.command == "run":
        automation = args.automation_dir.resolve() if args.automation_dir else None
        run(*launch_command(args, automation))
    else:
        globals()[args.command](args)


if __name__ == "__main__":
    try:
        main()
    except (RuntimeError, subprocess.CalledProcessError, OSError) as error:
        sys.exit(str(error))
