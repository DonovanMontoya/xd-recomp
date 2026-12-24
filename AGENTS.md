# Pokémon XD native port

The native source port ("Native source port" below) is the main version since
2026-12-21. The older recompilation, based on ModernGekko-Template, stays in the
tree; most rules above that section are about it. Its last state on its own is the
`legacy/recomp` branch.
The matching decompilation lives in the sibling `xd-decomp` repository.

- Preserve the owner's configured Git author and signing identity. Use work-type
  branch prefixes, and do not add assistant attribution to Git activity.
- Never track discs, extracted files, generated game code, native game modules,
  saves, screenshots containing game assets, or build output. Keep these under
  the ignored `iso/`, `extracted/`, `generated/`, `.cache/`, and `build/` paths.
- Only retail USA GXXE01 is currently supported. Verify the original main.dol
  SHA-1: `ff9e752ead9914af0b363ae6c831a34ccce189d2`.
- `./xd` is the XD-specific build and boot entrypoint. The original template
  Makefile remains available for generic experiments.
- Keep upstream source pinned in submodules. Prefer explicit local patches to
  silently editing upstream sources; document any changes that become necessary.
- A successful translation or module build does not establish a working game.
  Report actual boot/frame progress and native/fallback execution counters.
- ModernGekko uses Dolphin-derived hardware support and fallback CPU execution.
  Do not describe this prototype as a complete standalone HLE port or claim all
  game execution is statically recompiled without measurements.
- Keep development configuration and saves inside `build/user`. The packaged
  Mac app uses its dedicated `~/Library/Application Support/Pokemon XD Recomp`
  directory. Never overwrite the user's Dolphin or other game configuration.

- Widescreen is optional and defaults off. `frontend/camera.c` hooks retail USA
  camera routines and changes camera data in RAM; do not patch executable bytes.
  `frontend/widescreen.cmake` builds a modified copy of one renderer source under
  ignored build output. Keep upstream submodules clean.
- XD uses a mirrored perspective projection for 2D sprites/text. Orthographic
  screen passes handle framebuffer copies, and shadow passes also use orthographic
  projection; never apply the UI scale to these orthographic passes. Keep widescreen labeled a
  preview until more scenes and the Mac backend have been verified.

- The optional 60 FPS preview is independent of widescreen. `XD_60FPS=1` enables
  XD's native 60 Hz presentation scheduler via data/argument hooks in `camera.c`.
  Keep VI clock, elapsed-time accounting, and audio rate intact. Do not replace
  frame-rate choices with fast-forward or advertise unimplemented 120 FPS modes.
- The launcher font is the pinned ImGui Karla font, copied into runtime Sys
  resources by `target.cmake` and included with its existing font notices.

- Enhancement hooks live in `camera.c`; `hooks.cmake` copies the pinned mod loader
  to permit argument/return register updates for the versioned XD descriptor only.
  Preserve control/stack/status registers and upstream behavior for every other mod.
- Gameplay options and cheats live in `gameplay.c`, included by `camera.c`. XD hooks may
  change r3–r10, f1–f8 and callee-saved r14–r31; stack, r2/r13 and control registers
  are restored. The fallback JIT can skip hooked addresses inside a block, so add each
  new hook's function and its callers to the `interpret()` ranges and verify in game.
  Conditional skips use `enter_or_return`, which requires a `stwu r1` prologue.
- The Companion page exchanges `Live/state.txt` and `Live/request.txt` with the mod.
  Save-data edits happen only outside battle; the editor refuses unless its stat
  recalculation matches the game's stored stats.
- Save slots/backups use `saves.hpp`. Keep slot 1's existing card, separate extra
  slots, back up before restore, stage before retention pruning, and keep recovery
  snapshots separate from ordinary disk saves. Never autoload a snapshot.

## Status and next steps (2026-10-22)

- Experimental alpha, launcher 0.1.0 (renumbered from 0.7.0 for the native port). `frontend/version.hpp` is authoritative.
  Public distribution is superproject source and pinned submodule links only.
  GPL-3.0-only terms and dependency notices are in `LICENSE` and `NOTICE.md`.
  The bounded history/dependency review is recorded in `docs/publication-audit.md`;
  do not extend its findings to recursive dependency contents or histories.
- Camera/audio enhancement hooks now select interpreter ranges from
  `frontend/camera_ranges.h`, including hook bodies and direct branch callers.
  Static tests do not establish indirect dispatch coverage or in-game hook hits.
  Keep new hooks and callers covered and measure actual execution.
- `python3 scripts/check_portable.py` runs disc-free source and synthetic packaging
  checks on Linux/WSL. `.github/workflows/disc-free.yml` defines hosted CI; local
  success is not a hosted run result. No game boot is performed by this suite.
- `scripts/Install Mac.command` updates an existing extraction/module build;
  it rebuilds runtime/settings and packages the private app. Root
  `Setup Windows.cmd`, `Setup Mac.command`, `Setup Linux.sh` and `./xd setup` open
  the local setup page in `scripts/setup.py`, which builds the native port;
  `./xd setup --older` builds the recompilation. It imports/validates a disc, downloads pinned
  hashed dtk/build tools, checks the compiler, fetches pinned dependencies, and
  builds locally. See `docs/getting-started.md`; no bundled dtk is required.
  Current Mac build, launcher/input, text, Metal and gameplay remain unverified.
- Historical local gameplay reached the lab after the opening VR battle and
  exercised ordinary saving. Save reload, full playthrough and later-game cheat
  effects remain unverified. No new boot/frame/performance result is implied by
  release-readiness checks. Keep historical evidence distinct from current checks.
- `tests/ingame/run.sh STATE LOG` and `control.py` provide the earlier Linux/Xvfb
  automation workflow. States and captures are private ignored inputs/outputs,
  not fixtures supplied by a clone. Do not assume a current runtime or later save.
- Priorities: measure hook observability and current Mac behavior; validate text,
  timing, battle speed, later-game cheats, save reload and guarded Companion edits;
  implement endian-safe `.xk3` export then validated import; broaden widescreen/HUD
  coverage, improve fresh-machine setup and establish a Windows build.
- Use `docs/decomp-integration.md` for published timing, text, camera and layout
  findings. These remove broad decomp prerequisites, but do not prove hook/runtime
  correctness. `docs/player-features.md` carries feature acceptance scenarios.
- Galeforce (`./xd release`, `docs/galeforce-app.md`) is the distributable launcher: it bundles
  dtk, DolRecomp, pinned LLVM clang/lld and module support sources, and builds the
  game module on the player's machine from their disc (`frontend/game_setup.hpp`).
  Never bundle game data or a built module; keep the packager audit. Releases are
  drafts until the owner reviews the bundle and publishes. Changing anything that
  affects module builds changes the build ID and triggers a player-side rebuild.
  Packaged scratch-profile setup (UI and worker) and a windowed Metal boot to the
  startup screens were measured; Gatekeeper on a fresh Mac, file dialog/drop,
  gameplay from the release app and hosted CI are unverified.
- `scripts/package_launcher.py` builds the native-port downloads (project folder with
  its Git link plus a prebuilt launcher) and `.github/workflows/launcher.yml` runs it
  on Windows, Mac and Linux. A `v*` tag matching `frontend/version.hpp` makes a draft
  release from `docs/release-notes.md`; check the downloads, then publish it.
- Avoid full module rebuilds while decomp builds are running; frontend-only builds
  are light. Generated modules and packaged apps stay private; source licensing
  does not establish eligibility for a game binary release.

## Native source port (main version)

- `docs/native-port.md` is the plan and measured baseline. The port uses the guest
  model: `scripts/port_guest.py` compiles unmodified xd-decomp (pinned at
  `lib/xd-decomp`, `update = none`) with Clang for `powerpc-unknown-eabi` and
  `port/tools/xdlower` lowers that IR to host code over a 4 GiB guest window.
  `port_guest.py link` builds `xd-native` (Linux; Windows with `--host-triple
  x86_64-pc-windows-msvc`), and the bridge in `port/render` forwards GP commands to
  Aurora. Guest code uses the System V convention on Windows x86-64, because the
  decomp calls through mismatched prototypes. Measured: opening battle to the lab
  with all play options on Linux and on Windows D3D12, and a lab save/reload round
  trip on Windows. Windows also ran the opening to the lab on an RTX 2080; its exit-crash and
  cold-start fixes are unconfirmed there. Mac plays in a window on Metal. A scripted
  Linux playthrough reached the credits, also with widescreen and 60 FPS on (one room
  needed 60 FPS off; since fixed); parity and full Windows and Mac playthroughs
  are unmeasured. The launcher
  defaults to the port when a build is found; a saved engine choice is kept. Report census, boot and frame results, never only
  compilation.
- Guest patches live in `port/patches/xd-decomp-guest` (`port_tree.py --series guest`).
  Play options are host-side (`port/src/host/options.cpp`; `native.ini` in the user
  directory, default `build/user/native`). Never change guest source for an option.
  With 60 FPS on, code that steps once per frame runs twice as fast: hold the game's own
  frame lock while it runs (`fps60_lock_rate` in `hooks.cpp`) and measure its speed at both rates.
  Test runs use a copy of the card (`--card-a`) and their own `--user` directory.
- `scripts/setup.py` (`NativeSetup`) is the player's path and must keep working from a
  fresh clone on Windows, Mac and Linux. `scripts/port_toolchain.py` finds or installs
  LLVM 18 and MSVC for it and for `port_guest.py`. The launcher runs it with `--app` and
  draws its steps (`frontend/setup_client.hpp`, `app_state` in `setup.py`: change both together);
  the browser page is only for a clone without a launcher. The launcher shows a control for the
  native port only if the port honours it; the port rejects `native.ini` keys it does
  not know, so add an option to both together.
- Guest time follows VI retraces by default (virtual clock, busy-retrace hold in
  `port/src/host/vi.cpp`). Keep it that way: with host time, host stalls become
  long game frames, and XD's own wall test then lets the player tunnel through
  the lab elevator door. Use `--deterministic` for reproducible gameplay tests.
- Never edit `lib/xd-decomp`. Decomp edits are ordered patches in
  `port/patches/xd-decomp`, applied by `scripts/port_tree.py` to `build/port/decomp`.
  Guest-model edits are MWCC dialect fixes only, guarded by `XD_GUEST_MODEL`;
  patches 0001–0002 are the superseded host model (`TARGET_PC`). Run the decomp's
  SHA-1 build gate before moving patches upstream.
- `xdlower` must fail by name on anything it cannot lower exactly (inline asm it
  does not recognize, atomics, exceptions, dynamic allocas). Never let it emit a
  guess. Run `port_guest.py selftest` after changing it, and keep the self-test
  covering each lowering rule.
- Host code that replaces guest functions defines them as `xdg_<symbol>` with guest
  addresses as `uint32_t`, using `port/include/port/guest_runtime.h`. Keep save data
  byte-compatible with GameCube cards.
- `port_guest.py probe` and `scripts/port_archive_probe.py` must keep parsing every
  HSD archive on the disc with all relocations in range; rerun them after changing
  the lowering, the runtime, guest types or archive code.
- The census and port builds generate private headers from `main.dol` under
  `build/port`; a port binary is a native game module and is never distributed.
