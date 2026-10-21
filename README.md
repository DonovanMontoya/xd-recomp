# XD recompilation prototype

> **Disclosure:** This project is largely AI-generated work and remains an
> experimental alpha. Please review and test it before relying on it.
>
> This project is not affiliated with, endorsed by, or sponsored by any rights
> holder. It does not distribute the original game executable, game assets, disc
> images, extracted game data, generated game code, native game modules, saves,
> or packaged game apps. Bring your own legally obtained game content and keep
> it private. This source code is itself copyrighted and licensed as described
> below. This is not legal advice and does not guarantee that a particular use
> is permitted where you live.

## What it is

This is an experimental source project for recompiling the supported retail USA
release (`GXXE01`). [DolRecomp](https://github.com/ExpansionPak/DolRecomp)
translates the original GameCube executable into C, and
[ModernGekko](https://github.com/ExpansionPak/ModernGekko) runs that translated
code with Dolphin-derived graphics, audio, input, hardware support, and fallback
CPU execution.

It is a hybrid prototype—not a finished commercial-quality port, a replacement
for the game, or the separate [matching decompilation](https://github.com/DonovanMontoya/xd-decomp).

## How ready is it?

Historical local Linux testing reached the lab after the opening VR battle and
exercised dialogue, walking, menus, non-silent audio, and ordinary memory-card
saving. That is useful evidence, but it is not a promise about the current
checkout: a full playthrough and save reload have not been verified.

Current checks are mainly disc-free source and packaging checks. They cover
settings, saves, projection, hook policies, version consistency, and installer
rollback; they do not boot the game. No current boot, frame-rate, performance,
Mac, or Windows gameplay result is claimed. macOS build, Metal rendering,
controller input, launcher text, and in-game behavior still need device testing.
Windows support remains work to do.

Widescreen and 60 Hz presentation are optional previews, default off, and need
broader battle, cutscene, HUD, and Mac checks. Later-game cheats and Companion
edits also need in-game evidence. There is no 120 FPS mode. A successful build
does not establish full-game playability or universal compatibility.

See the [feature inventory](docs/player-features.md) for detailed acceptance
scenarios and the [publication audit](docs/publication-audit.md) for what belongs
in public source versus private local data.

## Quick start

The supported input is retail USA release `GXXE01` only. You need Git, Python 3, a
64-bit C11/C++23 toolchain, CMake, Ninja, `pkg-config`, and the platform
development packages required by the pinned ModernGekko instructions. GCC 13
was used for the historical Linux run. On macOS, install the Xcode Command Line
Tools and required build tools. This project does not bootstrap missing system
packages for you.

Clone the correct repository, initialize its pinned dependencies, and install
[dtk](https://github.com/encounter/decomp-toolkit) separately:

```sh
git clone https://github.com/DonovanMontoya/xd-recomp.git
cd xd-recomp
git submodule update --init --recursive --jobs 2
```

Then use your own legally obtained USA disc image (`.iso` or `.rvz`):

```sh
./xd extract --disc '/path/to/your-game-USA.rvz' --dtk /path/to/dtk
./xd verify
./xd --jobs 4 build
./xd run
```

The original `sys/main.dol` must have SHA-1
`ff9e752ead9914af0b363ae6c831a34ccce189d2`. Other regions and revisions are
unsupported. Keep the disc, extraction, generated files, module, saves, and
build output in ignored local paths; never upload them.

Useful commands after building:

```sh
./xd settings                      # configure the launcher
./xd probe                         # module ABI/native-input check, not gameplay
./xd smoke --seconds 30 --screenshot
./xd smoke --headless --graphics Null
```

The default graphics backend is Vulkan on Linux and Metal on macOS; use
`--graphics OGL` for OpenGL. A smoke pass means the core booted, frames advanced,
native dispatches occurred, and shutdown was clean. It does not prove gameplay
correctness or performance.

## Using settings and saves

`./xd settings` opens the launcher. **Save & play** applies choices on the next
launch; there is no in-game settings overlay. Available options include keyboard
and gamepad bindings, resolution, fullscreen, VSync, filtering, volume groups,
text speed, startup-logo skipping, camera adjustments, optional widescreen and
60 Hz presentation, save backups and extra slots, and experimental gameplay and
quality-of-life features.

Cheats are off by default. Ordinary saves, backups, and recovery snapshots are
separate: back up before restoring, keep snapshots separate, and never treat a
snapshot as an ordinary save. Companion edits are guarded and refused during
battle or when recalculated stats disagree with stored values. Development
profiles and saves live under `build/user`. Packaged macOS builds use their own
Application Support directory, separate from Dolphin; see [Mac installation and
rollback](docs/mac-installation.md) for its exact location.

## Tests and advanced notes

For disc-free checks on Linux/WSL:

```sh
git submodule update --init lib/ModernGekko
python3 scripts/check_portable.py
```

These synthetic checks need no disc, extraction, module, saves, or game boot.
Read [AGENTS.md](AGENTS.md) before contributing. Keep upstream pins and notices
intact, and never commit game inputs, extracted/generated data, native modules,
saves, game-asset screenshots, or build output. The root `Makefile` remains for
generic GameCube/Wii experiments; run `make help` for that separate interface.
The Mac installer updates an existing extraction/module build; it is not a fresh
machine bootstrap. See [Mac installation and rollback](docs/mac-installation.md).

ModernGekko's native and fallback counters use different units and are not a
native-coverage percentage. Static hook-range tests do not prove indirect
dispatch coverage or actual in-game hook execution. Remaining work includes
runtime hook measurement, timing/text/battle-speed validation, later-game and
save-reload testing, broader widescreen/HUD coverage, guarded `.xk3` exchange,
better fresh-machine setup, and a Windows build.

XD-specific source, scripts, and tests are **GPL-3.0-only**; see [LICENSE](LICENSE)
and [third-party notices](NOTICE.md). Those terms apply to this source project;
they do not grant rights to original game inputs or establish eligibility to
distribute compiled game code or private packaged apps.
