# Pokémon XD recompilation prototype

This is a separate experimental port project, based on ModernGekko-Template.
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

## Status and next steps (2026-10-19)

- Settings 0.6.0 (gameplay options, cheats, Companion) is on `main` and was delivered to
  the owner's Mac as `build/Pokemon-XD-Mac-Gameplay-Update.zip`. Not yet confirmed on the Mac.
- In-game testing: `tests/ingame/run.sh STATE LOG` boots a saved state under Xvfb :105
  (`.cache/ui-test/usr/bin/Xvfb :105`), and `tests/ingame/control.py` sends screenshot,
  memory, pad, and state commands. Local states: `build/gameplay/lab.sav` (lab) and
  `hall.sav` (controllable lab hallway). Only opening-area saves exist, so catch rate, snag
  retry, purification, HM forgetting, spending, Poké Spots, and EXP effects are untested.
  The owner can send a later Mac save.
- Next, in order: add `interpret()` ranges for the camera/audio hooks in `camera.c` (or fix
  hook skipping in ModernGekko upstream); PKHeX `.xk3` export/import from the Companion
  (XD party Pokémon are already 0xC4-byte XK3 records); GPLv3 LICENSE before going public;
  merge the Mac `.command` scripts into one installer; CI without a disc; a Windows build.
- The owner must decide the release model: players rebuilding from their disc (current),
  or shipping compiled game code. Generated modules stay private until then.
- Instant text, intro skip, and 60 FPS work wait on the decompilation thread
  (`xd-decomp`, branch `feat/recomp-support`). It is writing shared data headers and
  collecting frame-counting, viewport/HUD, text, save, and floor findings in its
  `build/recomp-findings.md`.
- Avoid full module rebuilds while decomp builds are running; frontend-only builds are light.
