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
