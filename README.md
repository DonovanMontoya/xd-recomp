# Pokémon XD recompilation prototype

An experimental alpha for Pokémon XD: Gale of Darkness, retail USA `GXXE01`
only. This is a separate port project from the matching XD decompilation.
Settings version: **0.6.0**, defined in [frontend/version.hpp](frontend/version.hpp).

For the implementation details, start with the [technical documentation](docs/README.md).
It covers translation, CPU dispatch/fallback, hooks, rendering, timing, saves,
and the Companion protocol, with links to the source.

[DolRecomp](https://github.com/ExpansionPak/DolRecomp) translates the original
PowerPC executable into C. [ModernGekko](https://github.com/ExpansionPak/ModernGekko)
hosts the compiled module with Dolphin-derived graphics, audio, input and hardware
support, plus fallback CPU execution. This is not a complete standalone HLE port.
Native dispatch and fallback counters use different units; they do not establish
a native instruction coverage percentage.

The public distribution is superproject source and pinned submodule links.
Supply your own disc locally. Disc images, extracted assets, generated game code,
native game modules, saves and the locally packaged Mac app must stay private.
Dependency contents are a separate boundary: pinned DolRecomp contains a game
screenshot. Do not publish recursive source bundles or describe recursive
checkouts/history as game-asset-free. See the bounded
[publication audit](docs/publication-audit.md).

## What has been verified

Earlier local Linux testing completed the opening VR battle and reached the lab,
with dialogue, walking, menus and ordinary memory-card saving. Reloading that save
and a full playthrough remain unverified. That interactive run recorded
11,609,012,072 native dispatches, 1,084,295,903 instruction-fallback hook calls and
zero rejected chunks. Audio was non-silent; its accuracy was not assessed.
An earlier 150-second graphical smoke check recorded 2,823 frames,
945,122,596 native dispatches and 17,952,231 instruction-fallback hook calls.
These are historical observations, not measurements of the current source.

Earlier Mac feedback confirmed setup and launch to the New Story prompt, with
missing menu letters reported. Current launcher, text correction, enhancements,
Metal rendering and performance still need device verification. No new boot,
frame, performance or Mac results are claimed by the release-readiness work.

Current source checks cover settings persistence, save handling, projection and
hook policies, version consistency and synthetic installer/package rollback.
Camera/audio hooks now have feature-selected interpreter ranges for hook bodies
and direct callers. Static range checks do not prove indirect dispatch coverage
or actual hook execution in game. See [decomp integration](docs/decomp-integration.md)
for contracts and remaining acceptance scenarios.

## Build from your disc

Linux is the recorded local gameplay platform. macOS has a local build/package
path, with current device validation pending. A Windows game build remains work
to do; Windows/WSL source checks do not establish Windows gameplay support.

Use a 64-bit C11/C++23 toolchain (GCC 13 was used on Linux), Git, Python 3,
CMake, Ninja and pkg-config, plus the platform development dependencies in the
[pinned ModernGekko instructions](lib/ModernGekko/README.md). On macOS install
Xcode Command Line Tools and the required build tools. LLVM is optional, not
required for the default C translation path.

Fetch the pinned dependencies for a local build:

```sh
git submodule update --init --recursive --jobs 2
```

On Ubuntu/Mint, `python3 scripts/local-sdk.py` can place development packages in
`.cache/sdk` without changing system packages; corresponding runtime libraries
must already be installed. Alternatively use system development packages.
The historical tool environment used CMake 4.4.4:

```sh
python3 -m venv .cache/tools-venv
.cache/tools-venv/bin/pip install cmake==4.4.4 ninja
```

Obtain [dtk](https://github.com/encounter/decomp-toolkit) separately, then extract
and build locally (RVZ input is supported):

```sh
./xd extract --disc '/path/to/Pokemon XD (USA).rvz' --dtk /path/to/dtk
./xd verify
./xd --jobs 4 build
./xd probe
./xd settings
```

The original `sys/main.dol` must have SHA-1
`ff9e752ead9914af0b363ae6c831a34ccce189d2`. Other regions/revisions are unsupported.
`./xd` is the XD entrypoint; the template Makefile remains for generic experiments.
`translator`, `translate`, `module` and `runtime` can be run separately.
`--opt 1` is the default module optimization; place `--opt 2` or `--opt 3` before
the subcommand to change it. `probe` checks the module ABI and five native `abs`
inputs, not gameplay. Translation/build success alone is not a working game.

On a Mac with extraction and module already built, run:

```sh
python3 scripts/install_mac.py --project /path/to/xd-recomp
```

Or open `scripts/Install Mac.command`. This existing-build updater verifies the
extraction, rebuilds runtime/settings and packages `build/mac/Pokemon XD.app`.
It does not bootstrap a fresh machine or build/download the game module.
Root `Setup Mac.command` is historical private setup: it expects an ignored bundled
`extern/dtk` tool absent from a plain clone. Use the manual steps above.
See [Mac installation and rollback](docs/mac-installation.md) for details.

## Run, settings and saves

```sh
./xd run
./xd smoke --seconds 30 --screenshot
./xd smoke --headless --graphics Null
```

Defaults are Metal on macOS and Vulkan on Linux; `--graphics OGL` selects OpenGL.
Smoke output stays in `build/smoke/<timestamp>`. A pass requires native dispatches,
advancing frames, a booted core and clean shutdown; it does not establish gameplay
correctness or performance.

`./xd settings` opens the launcher; **Save & play** applies choices on the next
launch. Settings are not an in-game overlay. Available options include:

- Display/audio/controls: render resolution, fullscreen, VSync, filtering,
  replacement textures, keyboard/gamepad bindings, dead zones and volume groups.
- Previews: widescreen (off by default), UI scale/edge placement, independent
  60 Hz presentation, battle-animation speed, faster/instant text, startup-logo
  skip, field distance/free camera and accessibility adjustments.
- Saves: five card slots, ordinary-save backups/restore and optional experimental
  recovery snapshots. Slot 1 retains the existing project card; never autoload
  a recovery snapshot or treat one as an ordinary save.
- Gameplay/cheats: catch multiplier/guaranteed catch, Shadow snag retry,
  purification speed, HM forgetting, EXP multiplier/shared EXP, infinite items,
  money/coupons never decreasing, Poke Spot suppression and walk through walls.
- Companion: live party/battle details, effectiveness and Shadow tracking,
  money/coupon actions, heart gauges and guarded Pokémon editing outside battle.

Cheats default off. Many later-game effects remain untested: catch/snags,
purification, HM forgetting, spending, Poke Spots and EXP rewards need relevant
saves and in-game evidence. Widescreen and 60 FPS remain previews pending broader
battle/cutscene and Mac checks. 60 Hz presentation preserves VI time and audio
rate; whole-game fast-forward is separate. No 120 FPS mode is implemented.
See [feature inventory and acceptance plan](docs/player-features.md) before
assuming any setting has full gameplay coverage.

For replacement textures, see [texture-pack setup](docs/texture-packs.md): use
the launcher's **Open texture folder** button and enable **Load replacement textures**.

Development profiles and saves stay under `build/user`; the packaged Mac app uses
`~/Library/Application Support/Pokemon XD Recomp`. Keep these separate from
Dolphin and other installations. Restore backs up the current save first;
automatic backups/snapshots require the launcher to remain open. Companion refuses
edits in battle or when recalculated stats disagree with stored stats.
The dedicated GXXE01 profile enables full texture-cache hashing for text and
disables the executable-rewriting save-state saving workaround. Ordinary saving
and recovery snapshots have different guarantees.

## Contribute and report bugs

Start with [AGENTS.md](AGENTS.md) and the
[decomp integration analysis](docs/decomp-integration.md). Keep upstream pins and
notices intact; use explicit build-time patches rather than editing submodules.
Keep discs, extraction, generated code, modules, saves, game screenshots and build
output in ignored local paths. Do not attach them to issues or pull requests.

Run the disc-free suite on Linux/WSL with Python 3, Bash, a C11 compiler and a
C++20 compiler; only the nonrecursive ModernGekko source is needed:

```sh
git submodule update --init lib/ModernGekko
python3 scripts/check_portable.py
```

The [CI workflow](.github/workflows/disc-free.yml) runs this suite without a disc
and uploads no app/artifact. Local success does not establish hosted CI success.
Tests use synthetic fixtures and ignored `build/portable-tests` output.

For bugs, include the commit, OS/architecture, compiler/backend, launcher version,
active settings, reproduction steps and original/off comparison. Report actual
boot/frame progress and native/fallback counters when available. Inspect logs
before sharing; remove personal paths, profile contents and private game data.
Do not include saves or asset-bearing screenshots. Describe visual failures in
text. A static check or build report should be labeled as such.

## Remaining work

1. Measure current hooks in game, including indirect/fallback dispatch, and verify
   current Mac build, input, text and rendering behavior.
2. Validate timing/text/battle-speed interactions and later-game cheats, save
   reloads and Companion edits against original/off baselines.
3. Add guarded PKHeX-compatible `.xk3` export/import using the recovered layouts.
4. Broaden widescreen/HUD scene coverage, improve fresh-machine setup and establish
   a Windows build. Keep platform claims tied to recorded results.

XD-specific source, scripts and tests are **GPL-3.0-only**: see [LICENSE](LICENSE)
and [third-party notices](NOTICE.md). Dependency and font notices retain their
respective terms. This does not grant rights to original game inputs or establish
eligibility for distributing compiled game code or the private Mac app.
