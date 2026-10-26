# Pokémon XD recompilation prototype

An experimental PC port project for Pokémon XD: Gale of Darkness. Bring your
own retail USA disc image, run setup once, then use the launcher to configure
controls and play. Launcher version: **0.7.0**.

This project includes substantial AI-generated code. Current testing is limited;
read the status below before relying on it for a playthrough. No game downloads,
assets, generated game modules, or ready-to-play game apps are provided.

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
This is separate from the [matching decompilation](https://github.com/DonovanMontoya/xd-decomp).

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
