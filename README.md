# Pokémon XD recompilation prototype

An experimental native-code build of Pokémon XD: Gale of Darkness (retail USA,
`GXXE01`). This is a separate project from the matching XD decompilation.

It boots, completes the opening VR battle, and reaches the lab with movement,
dialogue, menus, and ordinary memory-card saving working in a local playtest.
The Mac setup builds and launches according to device feedback; a reported
missing-letter issue is being checked with the standard XD texture-cache setting.
Audio accuracy, full native coverage, and a full playthrough remain unverified.

The prototype uses [DolRecomp](https://github.com/ExpansionPak/DolRecomp) to
translate the original PowerPC executable into C and
[ModernGekko](https://github.com/ExpansionPak/ModernGekko) to host the compiled
module. ModernGekko supplies Dolphin-derived graphics, audio, input, and hardware
support, with fallback CPU execution for code the module cannot execute. This is
not yet an Aurora-based standalone HLE port. Dusklight uses Aurora with the
Twilight Princess decompilation; that source-level integration is a different path.

No disc image, extracted assets, translated game code, or native game module is
included. Build these locally from your own disc. Keep generated modules private.

## Build on Linux

Requires Git, Python 3, CMake, Ninja, pkg-config, and a C11/C++23 compiler
(GCC 13 is used here). Fetch the pinned dependencies:

```sh
git submodule update --init --recursive --depth 1 --jobs 2
```

For Ubuntu/Mint, the local SDK helper downloads development packages into
`.cache/sdk` without installing or changing system packages:

```sh
python3 -m venv .cache/tools-venv
.cache/tools-venv/bin/pip install cmake==4.4.4
python3 scripts/local-sdk.py
```

The helper requires the corresponding runtime libraries to be present on the
host. Alternatively, install the development dependencies listed in the upstream
ModernGekko-Template instructions and use your system CMake.

Extract your own disc using [dtk](https://github.com/encounter/decomp-toolkit)
(the XD decompilation already has a local copy in `build/tools/dtk`). RVZ works:

```sh
./xd extract --disc '/path/to/Pokemon XD (USA).rvz' --dtk /path/to/dtk
./xd verify
nice -n 19 ./xd --jobs 4 build
```

Only the original retail USA executable is accepted:
`ff9e752ead9914af0b363ae6c831a34ccce189d2` (SHA-1).
Builds can take a while on the first run. `--opt 1` is the default for the game
module; use `--opt 2` or `--opt 3` before `build` or `module` to change it.

Individual steps are available as `translator`, `translate`, `module`, and
`runtime`. `./xd probe` validates the module ABI and runs five inputs through
the original game's statically translated `abs` function. `translate` caches by both original DOL and translator contents.
The generic template Makefile is retained for other experiments.

## Run and inspect

```sh
./xd run
./xd smoke --seconds 30 --screenshot
```

`run` uses Metal on macOS and Vulkan on Linux by default; `--graphics OGL`
selects OpenGL.
A display-free CPU boot check uses `./xd smoke --headless --graphics Null`.

Configuration, saves, and caches stay under `build/user`, separate from Dolphin
and other installations. Controller configuration uses Dolphin's
`build/user/Config/GCPadNew.ini` format. Dolphin's default keyboard mapping uses
X for A, Z for B, Return for Start, and the arrow keys for the main stick.
The initial render resolution is 1x (`640x528`); edit `build/user/config.ini`
to increase it. Existing user configuration is never overwritten.

`config/GXXE01.ini` disables Dolphin's default "Allow Memory Card saving with
Savestates" patch in this project's user profile. That workaround rewrites game
code and caused a native chunk to fail its original-byte hash. Ordinary saving
was verified in the opening lab; loading that save has not yet been tested.
The disabled save-state workaround is not provided.
The same profile explicitly enables full texture-cache hashing
(`SafeTextureCacheColorSamples = 0`), which upstream specifies to fix garbled XD
text. Existing Mac installations can apply it with `scripts/Fix Mac Text.command`
while the game is closed; the script backs up the profile first.

Optional environment overrides for this machine live in the ignored
`build/launch-env.json`. Supported keys are `VK_DRIVER_FILES`,
`LIBGL_ALWAYS_SOFTWARE`, and `__GLX_VENDOR_LIBRARY_NAME`; shell environment
variables take precedence. The current local file selects Mesa's software
Vulkan driver (`/usr/share/vulkan/icd.d/lvp_icd.json`). The NVIDIA driver stalls
during enumeration here, and this session cannot open the Intel render device
due to device permissions. No system GPU configuration was changed.
Remove or override this local file when testing hardware graphics.

Smoke checks write `build/smoke/<timestamp>/runtime.log`, `result.json`, and
runtime automation status. A pass requires native dispatches, advancing frames,
a booted core, and clean shutdown. This establishes boot activity, not gameplay
correctness, full native coverage, or performance. The runtime's automation
interface can also inject controller input and request screenshots.

## Current verification

- The local disc identifies as retail USA GXXE01, revision 0.
- Extracted main.dol matches the expected SHA-1.
- All executable sections translate with zero unknown opcodes: 759,047 recognized
  instructions and 1,649 embedded-data words across 187 generated chunks.
- All 19 upstream DolRecomp tests pass.
- Native x86-64 module linked successfully (187 generated chunks).
- Direct module ABI/disc validation and five native execution probes pass.
- The full runtime builds locally with GCC 13.
- A 30-second headless boot check passes (243 captured frames).
- A 150-second graphical check passes using software Vulkan: 2,823 captured
  frames, 945,122,596 native dispatches, controller input, title screen and
  no-save-file dialog, and clean shutdown.
- The graphical check reports zero rejected code chunks after disabling the
  save-state patch. Fallback remains active: it also reports 17,952,231
  instruction-fallback hook calls. Dispatch and fallback counts have different
  units and must not be treated as a native instruction coverage percentage.

The last graphical run is recorded locally under
`build/smoke/20261018-171735/` (`result.json`, `runtime.log`, `screen.png`).
It ran at roughly 0.37x console speed near the end; this is a boot prototype,
not a performance-tuned port. A subsequent interactive playtest completed the
opening Salamence/Metagross battle using Brick Break and Earthquake, including
damage, poison, and victory. It reached the lab, exercised dialogue, walking,
and menus, then displayed "Your progress has been saved!" and changed the
isolated memory-card file on disk. Reloading that save remains unverified.
The game emitted non-silent audio (a 2.048-second recording), but audio accuracy
has not been assessed. The run shut down cleanly with 11,609,012,072 native
dispatches, 1,084,295,903 instruction-fallback hook calls, and zero rejected
chunks. These counters have different units and do not establish native coverage.
3D battles ran around 8–11 FPS under software Vulkan.

## Settings menu

Run `./xd settings` after `./xd runtime`. The Mac app opens this menu before
starting the game. Choose **Save & play** to save your choices and launch.
Settings apply on the next game launch; this is not an in-game overlay.

- Graphics: Metal/OpenGL on Mac, Vulkan/OpenGL on Linux; 1x–6x internal render
  resolution; texture filtering through 16x; VSync, fullscreen, and FPS title.
- Audio: output volume.
- Controls: keyboard reference, connected gamepads, and standard GameCube
  profile generation with a backup of existing bindings.
- Game: normal/1.5x/2x game speed and compatible replacement texture packs.
  Fast-forward changes the speed of the entire game, not its animation FPS.

Preferences stay in the dedicated project profile. `xd-settings.ini` remembers
renderer, scale, and widescreen mode, while `config.ini`, `Config/GFX.ini`, and
`Config/Dolphin.ini` supply runtime settings. The menu preserves unrelated INI
keys, comments, and game patch entries. Metal is passed on the command line
because the upstream frontend INI parser only accepts Vulkan/OpenGL.
The XD full-texture-hash workaround is applied when saving settings.

The menu is an SDL3/ImGui executable, integrated through the CMake project hook
in `frontend/target.cmake`; no upstream submodule modifications are required.
The Display and Performance pages separate picture settings from frame timing.
The launcher uses a silver-and-indigo layout and the bundled Karla typeface.

The optional **Widescreen (16:9, preview)** mode combines native camera-data hooks
with a renderer correction for XD's flat sprites and text. Camera hooks run
before `GScameraGetPerspective` and the camera update, widening supported
full-screen camera aspects by 4/3 while preserving vertical FOV. Small viewports
and already-widened cameras keep their camera aspect. A separate return hook on
`GScameraSetViewport` adjusts menu-model viewports and scissors to match the
centered UI, without touching world or shadow viewports. No guest instructions or disc data
are modified. The runtime's generic widescreen hack stays disabled.

The UI correction recognizes XD's mirrored perspective projection for 2D
vertices. Orthographic framebuffer-copy, world, and shadow passes retain their
original matrices. UI stays centered at its original proportions;
full-screen menus may retain a centered 4:3 background. The CMake integration
builds a patched copy of `VertexManagerBase.cpp` under the ignored runtime build
directory and leaves upstream sources unchanged.

Local visual checks cover the opening lab, camera scrolling while walking, the
in-game menu, party screen, and the 3D summary portrait. These checks caught and repaired shadow
corruption from a broader projection rule. Battles, later maps, cutscenes, and
Mac rendering still need widescreen-specific verification. The camera hooks
currently cause one original camera chunk to use the runtime's fallback path;
this is not a fallback-free native port.

For the cumulative Mac update, expand `Pokemon-XD-Mac-Widescreen-Update.zip`,
close the existing game/menu, and open `Update Mac Widescreen.command`. Then
open `build/mac/Pokemon XD.app` and select Display > Screen format >
Widescreen (16:9, preview), followed by Save & play. The update includes the
settings menu and builds the small native camera library locally; it reuses the
existing compiled game module. The updated Mac build/launch remains unverified.

Camera-data and projection-policy checks:

```sh
cc -std=c11 -Ilib/ModernGekko/include tests/camera_test.c -lm -o build/camera-test
build/camera-test
c++ -std=c++23 -Ifrontend tests/widescreen_test.cpp -o build/widescreen-test
build/widescreen-test
```

Local checks: the settings target builds, all five pages share the same persisted
configuration, the upstream config parser accepts saved EFB resolutions, and a
UI interaction check exercises Save and Save & play using the real native
module. The configuration test verifies repeated saves preserve existing input
profiles, unrelated settings, and bare patch-name lines:

```sh
c++ -std=c++23 -Ifrontend -Ilib/ModernGekko/tools tests/settings_test.cpp \
  lib/ModernGekko/tools/frontend_config.cpp -DMODERNGEKKO_GAMECUBE_CONTROLLERS \
  -o build/settings-test
build/settings-test
```

For an existing Mac setup, expand `Pokemon-XD-Mac-Settings-Update.zip` and run
`Update Mac Settings.command`. It reuses the compiled game module, builds the
settings/runtime targets, and backs up the previous application before packaging
the replacement. This updated Mac menu still needs device build/launch
verification; the previous app was confirmed to launch by the owner.

## High-DPI launcher rendering

The settings renderer applies `io.DisplayFramebufferScale` to SDL before drawing,
so geometry and clipping use the same logical-to-pixel transform on Retina
screens. This is separate from the game's render resolution. The transform is
refreshed each frame to handle window/display changes.

`python3 tests/settings_retina_test.py` (Pillow required) compares captures at
1x and simulated Retina 2x, covering the header, scrolling settings, and action
buttons. The fixed build passes; removing the SDL render-scale call reproduces
the clipping mismatch and fails the check. Captures stay in `build/retina`.
`--screenshot-scale 2` renders to a doubled offscreen target for this test.
Actual Mac/Metal verification is still needed.

The cumulative `Pokemon-XD-Mac-Display-Fix.zip` includes the settings and
widescreen preview updates. Close the game/settings window, expand it, and open
`Update Mac Display.command`, then reopen `build/mac/Pokemon XD.app`.

## Mac setup

Expand `Pokemon-XD-Recomp-Mac-Setup.zip`, then open `Setup Mac.command` in
`Pokemon-XD-Recomp`. Keep the original retail USA RVZ in Downloads or select it
when prompted. Setup requires Xcode Command Line Tools and builds locally; the
archive contains source and dependencies, not prebuilt Mac executables.
The resulting application is `build/mac/Pokemon XD.app`.
It uses Metal and keeps saves/configuration in
`~/Library/Application Support/Pokemon XD Recomp`.

The owner confirmed setup completed and the app launched on the Mac. A device
screenshot reached the New Story prompt but showed persistently missing menu
letters. A separate `Pokemon-XD-Mac-Text-Fix.zip` was delivered to enable the
upstream texture-cache workaround in the existing user profile. Its effect on
the Mac is pending verification; Mac performance and gameplay remain unmeasured.
The source/setup archive and original RVZ were privately delivered via Tailscale.


## Upstreams

Based on [ModernGekko-Template](https://github.com/ExpansionPak/ModernGekko-Template).
The submodules pin DolRecomp and ModernGekko; their licenses and notices remain
with their sources. No changes to the XD decompilation are required.


## 60 FPS preview

Performance > Frame rate offers Original (default) and 60 FPS (preview).
The preview uses XD's own 60 Hz scheduler, equivalent to its debug menu's
60 FPS selection. It changes `GSgfxVideoSetLockFrameRate` requests to zero and
clears the saved presentation countdown before retrace. Original VI timing,
audio rate, elapsed-time calculation, and game-speed settings are retained.
Camera and timing hooks are selected independently; either option works alone.
Guest executable bytes and disc data are unchanged. Enabling the timing hooks
moves the original video chunk to fallback execution.

A local comparison from the same lab save measured 62 presentations over 62
VI ticks in preview mode, versus 32 over 65 ticks in Original mode. Render delta
was approximately 1 and 2 VI ticks respectively. This verifies presentation
cadence and the existing timebase, not all scene-specific animation timing.
The original mode is mixed-rate, so it is not labeled a universal 30 FPS cap.
60 FPS remains a preview until battles, effects, cutscenes, and Mac performance
receive broader verification. There is no 120 FPS or uncapped mode yet.

The cumulative Mac package is `Pokemon-XD-Mac-Performance-Update.zip`.
Close the game/menu, unzip it, run `Update Mac Performance.command`, then reopen
`build/mac/Pokemon XD.app`. It includes the redesigned UI, Retina fix, widescreen,
and frame-rate preview, reuses the existing game module, and preserves saves.


## Verifying Mac launcher updates

Settings 0.4.1 prints its version with `xd-settings --version` and displays it
beneath the game title. The updater selects the actual app in `build/mac` rather
than guessing the project location, verifies the rebuilt and installed launcher
versions, then opens that exact app. Packaging refuses stale settings binaries.
The old dark tabbed launcher is not the current silver/sidebar design.

`python3 tests/settings_retina_test.py` now also sends SDL mouse events to the
fullscreen checkbox and Save settings, and verifies the saved choice at both
1x and simulated Retina 2x. The captures still compare geometry and clipping.
This validates the shared logical input/render coordinate system locally;
actual Mac mouse alignment remains a device check.


## Enhancement settings (0.5.0)

The launcher now includes all nine requested enhancement categories:

- **Game:** 1.5x/2x battle animation preview, normal/fast/instant dialogue reveal,
  and quick startup logos. Battle model/camera animation, move-sequence delta,
  and battle waits are adjusted separately from music and menu time. Instant
  text sets the live dialogue tasks to immediate mode and retains confirmation keys.
  Logo movies enter their normal stop state once decoding is initialized;
  startup resource/sound-bank initialization is retained.
- **Controls:** editable device and all controller-1 button/stick/trigger/D-pad/
  rumble expressions, keyboard defaults, input recording, dead zones, and a
  GameCube/Xbox/PlayStation reference guide. The guide does not replace the
  original game's embedded button artwork. Applying bindings first backs up the
  existing profile. Other controllers and unrelated INI keys are preserved.
- **Camera:** field distance, debug-camera sensitivity, and optional free camera.
  Left stick moves; right stick looks; Y enables vertical movement; R changes
  FOV; L slows movement. The people update is blocked while the free camera is
  active in eligible field camera modes. Scripted moving cameras and battles
  retain control. Restart with the option off to return to normal camera use.
- **Display:** 80–120% game UI size and a widescreen edge-placement preview.
  Original full-screen surfaces are excluded. Menu-model viewports/scissors
  follow the same scaling as the flat UI. Batch-based edge placement may need
  per-menu corrections; larger UI sizes can clip some layouts.
- **Audio:** master, music, effects and Pokémon cry volume. Music uses sequence
  and stream volume paths. Effect volume is adjusted at the voice controller;
  known cry IDs are read from the retail Pokémon data table. Some unusual
  playback paths still need device/gameplay coverage.
- **Accessibility:** reduced bright filter colors, disabled move camera shake,
  and brighter dialogue task colors with the original shadow. Flash reduction targets
  bright filter overlays; it is not a guarantee of removing all flashes.
- **Saves:** five isolated memory-card slots, manual/automatic ordinary-save
  backups, restore with a backup of the current save first, and optional timed
  or manual recovery snapshots. Slot 1 retains the original project card;
  slots 2–5 start empty. The last ten backups are kept per slot. Automatic
  backups/snapshots require the launcher to remain open; closing it is blocked
  while its game child is running. Recovery snapshots are build-specific,
  experimental, and do not roll back disk saves. Ordinary in-game saving remains
  recommended; snapshots are never loaded automatically.

Preferences are stored in the `[Enhancements]` section of `xd-settings.ini`.
Gameplay changes default off/original and separate audio channels default 100%.
Ordinary-save backups default to five minutes; recovery snapshots default off.
Settings apply on next launch. Manual snapshots can be requested from the
launcher footer while the game is running.

`frontend/hooks.cmake` builds a modified copy of the pinned mod loader. Only
hooks from the retail GXXE01 `xd.widescreen` descriptor version `0.3.0` may change
argument/return registers r3–r10 and f1–f8, and callee-saved r14–r31 (the
caller's locals at an instruction hook). Stack, small-data bases, control/status
registers are restored, and every other mod retains upstream hook behavior.
Battle speed hooks the high-level render-module post-update; the low-level model
engine stays available to native code. The original upstream implementation restores all hook registers, so merely
changing a C callback argument would otherwise have no effect. The native
replacements for the small frame-time getters preserve original pause/elapsed
semantics and avoid tracking a return hook on every timing query. No guest
instructions are rewritten and submodules stay clean. Additional options can
increase fallback execution and reduce performance; enable previews individually.

Local checks include real-dispatch register isolation, gameplay clock/context
and pointer bounds, channel scaling, source-color restoration for filters,
free-camera guards, settings persistence, slot isolation, backup retention/
restore, and real SDL mouse input plus 1x/2x Retina captures. Graphical checks
cover startup movie skipping, volume hooks, field camera distance, and menus;
recovery state creation and a fresh-process recovery launch were exercised.
Free camera movement was also visually checked in the lab. An opening VR-battle
attack exercised the battle visual delta and live instant/contrast dialogue hooks.
The edge-placement preview showed overlapping battle-menu elements and should
stay off for normal play. Broader battle/effect/camera timing, physical gamepads,
Mac rendering, and sustained Mac frame rate still need device/gameplay verification.

## Gameplay options, cheats, and companion (0.6.0)

`frontend/gameplay.c` (included by `camera.c`) adds these options. Every option defaults off.

- **Game page:** catch-value multiplier (2x/4x/guaranteed) at `WS_BALL_THROW`;
  snag retry, which leaves an unsnagged enemy Shadow Pokémon at 1 HP in
  `WS_HP_DEC` while the player's battle bag still holds a Poké Ball; purification
  speed (2x/4x/open on next reduction) at `pokemonAddDp`, the common heart-gauge
  reduction used by battle, walking, Call, scents, and the Purify Chamber.
  Purification still completes at the Relic Stone. HM forgetting clears the
  three HM checks in the move menu, level-up in battle, and the script op.
- **Cheats page:** EXP multiplier (base yield in `WS_GET_EXP`, so later shares and
  multipliers still apply), shared EXP (full participant share for every eligible
  party member), infinite items (battle use, bag use, scents; selling, tossing,
  depositing, and giving held items are unchanged), money and coupons never
  decrease, no Poké Spot encounters, and walk through walls. Walking through walls is
  only a live switch. It skips the player's wall test; height and event triggers still
  run. Leaving walkable ground drops the player below the map.
- **Companion page:** works while the game runs. The mod writes
  `Live/state.txt` every 20 frames from XD's per-frame anti-Action-Replay task
  and reads `Live/request.txt`. The page shows:
  - **Battle:** both sides and Shadow status, plus the player's moves with
    type, category, power, accuracy, PP, and effectiveness against the
    opponent's current types.
  - **Shadow tracker:** seen, snagged, and purified counts, the Shadow
    Pokémon lost to Miror B., and the heart gauges awaiting purification.
  - **Party and actions:** the party; setting money and coupons to max; opening
    party heart gauges; the walls switch.
  - **Pokémon editor:** nature, shininess with the gender byte preserved,
    ability slot, IVs, EVs, and moves.

  Names come from the game's own text tables. Save-data requests are refused
  during battle. The editor first recomputes the stored stats with the Gen III
  formula and refuses to edit unless they match the game's values. Unpurified
  Shadow Pokémon cannot be edited.

The runtime's fallback JIT can run past a hooked address inside one block. A battle
item use skipped both the `_decItem` entry hook and the `_actTukauNormal` return hook,
and disabling `JITFollowBranch` did not help. The runtime's interpreter checks every
instruction. Each enabled gameplay option therefore adds its hooked functions and their
callers to `STATICRECOMP_FALLBACK_RANGES` before the core starts. The added ranges are
listed in `gameplay_hooks()`. Earlier camera/audio hooks do not add ranges yet.

Unit checks:

```sh
cc -std=c11 -Ilib/ModernGekko/include tests/gameplay_test.c -lm -o build/gameplay-test
build/gameplay-test
```

In-game checks (Linux, software Vulkan):

- **Opening VR battle:** using an X Attack kept the bag count at 3, and the battle
  finished normally with every option on. The battle panel matched the game's
  matchups (Earthquake super effective, Dragon Claw resisted against Metagross).
- **EXP hook:** reached at the battle reward step.
- **Companion:** party, Shadow roster, and move names decoded from the game text.
  A battle-time save request was refused. Setting money and coupons to max and
  editing Eevee's nature, shininess, IVs, EVs, and moves worked, with stats
  recalculated.
- **Walls:** in the lab hallway, the player passed through a glass wall and stopped
  at it again after the switch was turned off.

Not yet exercised in game, because the available saves are from the opening:
catch rate, snag retry, purification, HM forgetting, spending money or coupons,
Poké Spots, the EXP multiplier's effect on a real reward, and shared EXP.
