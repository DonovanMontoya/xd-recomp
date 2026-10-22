# Settings, saves, and process lifetime

The launcher and game are separate processes. The launcher reads/writes the
profile, exports enhancement options, and spawns the runtime with the extraction,
module, renderer, and user-directory paths. Its continued lifetime also matters
for scheduled save backups and recovery requests.

The development profile is `build/user`. The packaged Mac app uses
`~/Library/Application Support/Pokemon XD Recomp`. Neither path is the user's
ordinary Dolphin profile. Keep that separation when adding tools or migration
code; searching for the first Dolphin configuration on the machine would break
the project's save/configuration ownership model.

## Which file owns a setting?

[`settings.hpp`](../frontend/settings.hpp) translates launcher choices into
several existing configuration formats:

| File under the user directory | Main responsibilities |
| --- | --- |
| `xd-settings.ini` | Launcher renderer/scale/widescreen/frame-rate choices and `[Enhancements]` options |
| `config.ini` | Runtime frontend resolution, fullscreen, FPS title and compatible backend value |
| `Config/GFX.ini` | Aspect mode, filtering, VSync, replacement textures |
| `Config/Dolphin.ini` | Master volume, whole-game speed, selected extra-slot GCI folder |
| `Config/GCPadNew.ini` | Controller expressions and dead zones |
| `GameSettings/GXXE01.ini` | XD-specific texture hashing and patch configuration |

Dolphin applies its keyboard defaults only when `GCPadNew.ini` has no sections.
A `[GCPad1]` section without a `Device`, such as one holding only dead zones,
leaves player 1 unmapped. With **Set up controls automatically** (the default
unless the profile already names a device), every launch rewrites the file so the
keyboard and the first connected SDL gamepad both drive player 1; the gamepad is
the default device and keyboard bindings use device-qualified expressions.
Saving custom bindings or **Use gamepad** switches `[Launcher] Controls` to `Custom`.

The selected Metal backend travels through the runtime command line. The pinned
frontend INI parser accepts Vulkan/OpenGL values, so writing `Metal` into that
field would make the file unreadable by that parser. Launcher state retains the
actual selected renderer separately.

The INI helper retains lines, comments, unknown keys, and bare patch-name lines.
It replaces selected keys rather than regenerating the profile from a fixed
schema. Each file is written to a temporary sibling and renamed after a checked
close. Saving several INI files is not one atomic transaction across the set.
Don't infer crash consistency for the entire profile from a single-file rename.

The launcher has no separate save step. It writes settings as soon as a control
finishes changing (sliders on release), again before **Play**, and on exit.
Settings are disabled while the game runs, so a running game never sees a
half-applied profile.

## Options become launch-time environment

The launcher exports `XD_WIDESCREEN`, `XD_60FPS`, `XD_LIVE_DIR`, and `XD_`-prefixed
enhancement values before spawning the runtime. The direct Python run path
performs its own preference export. `moderngekko_get_mod()` reads those values
and builds the enabled descriptor before the core starts.

That explains why most options require a restart: they affect which hooks,
replacements, and interpreter ranges exist. Changing the INI while the game is
running does not rerun descriptor construction. The Companion wall switch is
an explicit live exception, provided its hook was enabled at launch.

The launcher passes `--no-mods` and an explicit `--mods` path for its XD library.
Its purpose is a controlled mod set rather than discovering arbitrary unrelated
mods. If investigating a launch difference, compare actual arguments and
environment instead of assuming `./xd run` and a packaged app took identical
setup paths.

## Process ownership

`play()` uses `posix_spawn`, redirects output to `Logs/runtime.log`, and retains
the child PID. The UI polls child completion. It blocks normal launcher closing
while that child is running, because the launcher owns scheduled tasks and live
controls. On exit it can make a final ordinary-save backup when enabled.

The launcher uses SDL3 and ImGui. Logical UI coordinates and framebuffer pixels
differ on Retina displays. The renderer applies `DisplayFramebufferScale` to SDL
so geometry and clipping use the same transform; the test capture path can
render at simulated 2x. That validates the coordinate policy locally, not the
actual Mac display/input stack. The controller-style selection is a reference
guide; it does not replace embedded game glyph artwork.

## Ordinary save slots

The code uses GCI-folder card storage. Slot indexes in code are zero-based;
the UI labels them 1–5:

| UI slot | Path under the user directory |
| --- | --- |
| 1 | `GC/USA/Card A` |
| 2–5 | `SaveSlots/slot-N/USA` |

Slot 1 keeps the original project card. Selecting an extra slot changes
`GCIFolderAPath`; switching back clears that override. Extra slots start separate
and empty. Slot switching is profile selection for the next launch, not an
in-process swap of the running game's save memory.

## Backup staging and retention

[`backup_card()`](../frontend/saves.hpp) copies regular, nonsymlink `.gci` files
into a hidden `.pending-<timestamp>` directory. It compares modification time
and size before/after each copy and rejects a file that changed during copying.
For scheduled backups, files modified within the last two seconds are skipped.
After a usable backup is complete, the pending directory is renamed to its
visible timestamp. Only then are backups beyond the newest ten pruned.

This protects against several ordinary races and prevents pruning before a new
backup is staged. It is not a memory-card lock or a filesystem snapshot. A
same-size/same-timestamp change could evade the comparison, and skipping a recent
file does not prove the copied set represents a transactionally consistent
multi-file card. Back up after saving finishes when preparing an important test.

`restore_card()` first checks that the selected directory belongs to the selected
slot's backup list. It copies the selection into a separate restore stage
**before** making a backup of the current card. Otherwise retention pruning
could remove the backup being restored. It then replaces staged `.gci` files
using temporary target files and renames, and removes the stage.

Restore is not a whole-directory transaction and does not erase unrelated target
files. A failure midway can leave some files restored and others unchanged; the
pre-restore backup is the recovery source. Preserve that backup when diagnosing
a failed restore. Do not describe this as an atomic rollback of every card file.

## Recovery snapshots are machine state

Recovery uses runtime automation `save_state` commands. The launcher queues a
command by writing a temporary file, then renaming it into the automation
`commands/` directory. The destination is
`Recovery/slot-N.sav`; each slot has a separate recovery path. Creation is
optional, manual or timed, and experimental.

A recovery state includes emulated machine state and is tied to compatible
build/runtime behavior. It is not the same thing as an ordinary GCI save.
Loading one does not promise to roll disk saves backward. The UI only loads a
recovery when the player explicitly asks; that launches the child with
`--load-state`. No snapshot is automatically loaded at startup.

The project's GXXE01 profile disables Dolphin's executable-rewriting
save-state/memory-card workaround to preserve native code verification. This
reinforces why ordinary saving, card backup, and recovery need separate
acceptance tests rather than one generic “save works” checkbox.

## Changes that need particular care

When changing settings, test repeated saves with comments, unknown keys, and
patch-name lines present. When changing saves, test slot isolation, empty cards,
retention boundaries, selected-oldest-backup restore, and failures before and
after staging. When changing process lifetime, test normal child exit, launch
failure, launcher close attempts, and backup scheduling. The existing portable
tests cover parts of these contracts; real card reload and device behavior still
need game/runtime evidence.
