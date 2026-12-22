# Pokémon XD native port

A native PC, Mac and Linux port of Pokémon XD: Gale of Darkness, built from the
completed [matching decompilation](https://github.com/DonovanMontoya/xd-decomp).
The game's own C and C++ source is compiled for your computer; there is no
emulated CPU. You need your own retail USA disc image.

This project includes substantial AI-generated code. No game downloads, assets,
built games or generated game code are provided.

An older version, which recompiled the game's executable and ran it on
Dolphin-derived hardware support, is still here. See
[the older recompiled version](#the-older-recompiled-version).

## Status

| Platform | State |
| --- | --- |
| Mac (Apple Silicon) | Builds and plays in a window, with Metal |
| Linux x86-64 | Builds and plays; tested headless with a software renderer |
| Windows x86-64 | Builds and plays; short graphics-card test passed; fixes for a crash on exit and slow first run await a retest |

A scripted playthrough on Linux has finished the main story, credits included. Full
playthroughs on Windows and Mac are still unverified, and controllers have had little
testing. Measured runs and known gaps are in
[the native port guide](docs/native-port.md).

Play options, all off by default except where the launcher's Mac package turns
them on: widescreen, 60 FPS, higher resolution, anti-aliasing, fast text and battle
speed. Cheats, the Companion, texture packs and save slots exist only in the
older version for now. Each version keeps its own memory card.

## Build the native port

There is no one-step setup for the native port yet. You need Python 3.11 or
newer, CMake, Ninja, Clang/LLVM 18 with the PowerPC target, and the disc extracted
to `extracted/GXXE01`.

```sh
git clone https://github.com/DonovanMontoya/xd-recomp.git
cd xd-recomp
git submodule update --init lib/aurora
git submodule update --init --checkout lib/xd-decomp
git -C lib/xd-decomp submodule update --init extern/musyx

export XD_CLANG=/path/to/clang XD_LLVM=/path/to/llvm-18
python3 scripts/port_guest.py link       # build/port/guest/xd-native

cmake -S port/render -B build/port/render -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/port/render --target xdrender
cp build/port/render/libxdrender.* build/port/guest/

build/port/guest/xd-native --widescreen --fps60
```

Windows game builds are cross-compiled from WSL. That, the Mac app package, all
options and the debugging tools are covered in
[the native port guide](docs/native-port.md). The launcher picks the native port
by default when it finds a build.

# The older recompiled version

The rest of this page is about the older version. Its launcher version is
**0.7.0**. The state of the project before the native port became the main version
is on the `legacy/recomp` branch.

## Get started with the Galeforce app (Apple Silicon Mac)

**Galeforce** is the downloadable launcher. Open it, choose your USA disc image, and
it extracts the game and builds native code on your Mac with its bundled tools.
That takes a few minutes the first time. No compiler, Git or source checkout is
needed, and the download contains no game data. See
[the Galeforce app](docs/galeforce-app.md) for how it works and how releases are built.
No release has been published yet; `./xd release` builds the app locally.

## Build from source

The setup assistant works on **64-bit macOS and Linux**. Native Windows game
setup is not available yet. You need your USA XD disc image (`.rvz`, `.iso`, or
`.gcm`), an internet connection for tools/dependencies, and several gigabytes of
free space. Extract ZIP/7z archives before choosing the disc.

Install Python 3.11 or newer, Git, a C/C++23 compiler, and `pkg-config` first.
On Mac, use Xcode Command Line Tools for the compiler. Linux also needs the
runtime's platform development libraries. See [first-time setup](docs/getting-started.md)
for the prerequisite details and help with missing tools.

1. Clone the project:

   ```sh
   git clone https://github.com/DonovanMontoya/xd-recomp.git
   cd xd-recomp
   ```

   Use a Git clone rather than the source ZIP so setup can fetch the pinned
   dependencies.

2. Open **Setup Mac.command** on Mac, or run `sh 'Setup Linux.sh'` on Linux.
   `./xd setup` opens the same assistant. Keep its Terminal window open.

3. In the browser page, choose or drop your disc image, then select
   **Prepare game**. Setup verifies the USA executable, downloads a pinned
   extraction tool and local build tools, fetches dependencies, and builds the
   game on your computer. The page shows progress and build errors. Your disc
   stays on this computer.

4. Select **Open settings**, configure your controller if needed, then choose
   **Play**. Settings save as you change them. Start with the original defaults;
   try previews individually after the game works.

You don't need to install dtk separately or enter extraction/build commands for
this path. Setup checks the basic tools but does not install system packages or
request administrator access. A missing compiler/library still needs to be
installed before the build can finish. A successful build does not establish
full-game playability.

After the first setup, open `build/mac/Pokemon XD.app` on Mac or run
`./xd settings` on Linux. Don't rebuild before every session. If setup fails,
its log is `build/setup/setup.log`; retrying reuses the imported disc and completed
build work. See [setup and recovery instructions](docs/getting-started.md).

## Settings and features

The launcher provides:

- Resolution scaling, fullscreen, VSync, filtering, and
  [Dolphin-format texture packs](docs/texture-packs.md).
- Keyboard/gamepad bindings, stick dead zones, volume controls, and controller
  reference guides.
- Optional widescreen, 60 Hz presentation, text speed, logo skipping, battle speed,
  camera, and accessibility previews.
- Five save slots, ordinary-save backups/restore, and optional experimental
  recovery snapshots.
- Catch, EXP, purification, item, money, and other optional gameplay changes.
- A live Companion with party/battle information, Shadow tracking, and guarded
  Pokémon editing outside battle.

Cheats default off. Most settings take effect on the next game launch; this is
not an in-game overlay. The controller reference guides do not replace the
game's embedded button artwork. There is no 120 FPS mode.

Widescreen, 60 FPS, battle speed, recovery snapshots, and several enhancements
remain previews. See the [feature inventory](docs/player-features.md) for what
still needs gameplay testing.

## Current status

Earlier Linux testing completed the opening VR battle and reached the lab with
walking, dialogue, menus, non-silent audio, and ordinary saving. That is historical
evidence, not a fresh test of the current source. Save reload and a full
playthrough remain unverified. Later-game cheats need relevant in-game tests.

Earlier Mac feedback reached the New Story prompt. Current Mac setup, launcher,
Metal rendering, controls, text, sustained frame rate, and gameplay still need
device verification. Windows/WSL source checks do not establish native Windows
support. No new boot/frame/performance claim is made by the setup changes.

The setup assistant has synthetic tests for imports, retries, download checks,
wrong-disc failures, save preservation, and local requests. Its real Linux dtk
download/version and disc-info path was checked, and the page was rendered in a
browser. A fresh-machine complete build and Mac interaction remain unverified.

## Saves and updates

Development saves/settings live under `build/user`. The packaged Mac app uses
`~/Library/Application Support/Pokemon XD Recomp`, separate from your ordinary
Dolphin profile. Keep these directories when rebuilding or updating.

Ordinary saves, their backups, and recovery snapshots have different purposes.
Restore backs up the current save first; recovery snapshots are build-specific,
experimental, and never loaded automatically. Companion edits must be saved
normally in game to persist. See [settings and saves](docs/settings-and-saves.md).

For an existing Mac extraction/module build, `scripts/Install Mac.command`
rebuilds the small runtime/settings components and packages a replacement app
with rollback. See [Mac updates](docs/mac-installation.md).

## How it works

[DolRecomp](https://github.com/ExpansionPak/DolRecomp) translates the original
PowerPC executable into C. [ModernGekko](https://github.com/ExpansionPak/ModernGekko)
runs the compiled translation with Dolphin-derived graphics, audio, input,
hardware support, and fallback CPU execution. This is not a complete standalone
HLE port. Native/fallback counters have different units and do not establish a
native-coverage percentage.

Only retail USA `GXXE01` revision 0 is supported. Setup verifies the original
`main.dol` SHA-1: `ff9e752ead9914af0b363ae6c831a34ccce189d2`.

For the implementation, start with the [technical documentation](docs/README.md).
It covers CPU dispatch and fallback, hooks, rendering/timing, the Companion
protocol, saves, and testing. Advanced/manual commands remain available through
`./xd`; see the [build pipeline](docs/build-pipeline.md). The template Makefile
is retained for generic experiments.

## Testing and contributing

On Linux/WSL, run the disc-free checks with Python, Bash, CMake 3.20 or newer,
and C/C++ compilers:

```sh
git submodule update --init lib/ModernGekko lib/DolRecomp
python3 scripts/check_portable.py
```

These checks use source and synthetic fixtures, not a game boot. Read
[AGENTS.md](AGENTS.md) before contributing. For bugs, include the commit,
platform/backend, active settings, reproduction steps, and the relevant error.
Remove private paths/data from logs; do not attach discs, saves, generated code,
or screenshots containing game assets.

The public distribution is this repository's source and pinned submodule links.
Do not publish recursively assembled dependency bundles: the pinned upstream
DolRecomp repository contains a game screenshot. See the bounded
[publication audit](docs/publication-audit.md).

XD-specific source is **GPL-3.0-only**; see [LICENSE](LICENSE) and
[third-party notices](NOTICE.md). Dependency/font notices retain their own terms.
The project is not affiliated with the game's rights holders. Its software
license grants no rights to game inputs, and the locally packaged Mac app
contains private game data and must not be uploaded as a public release.
