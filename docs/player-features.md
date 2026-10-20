# Player-facing release priorities

This checklist records the owner's requirement that public-release work cover
port features, quality of life, and cheats as well as installation and boot.
It is an implementation inventory and acceptance plan, not a claim of measured
community demand. Source baseline: recomp e283b3c, Settings 0.6.0.

## Existing features to retain and verify

- Display: resolution scaling, fullscreen, VSync, anisotropic filtering,
  replacement texture loading, optional widescreen and UI scaling.
- Performance: original timing, optional 60 Hz presentation, whole-game
  fast-forward, and separate battle-animation speed options. These have distinct
  semantics; test them separately and in combination.
- Controls: keyboard/gamepad bindings, stick dead zones, rumble bindings, and
  controller reference guides. The Xbox/PlayStation guide does not replace
  embedded game button artwork.
- Quality of life: faster/instant dialogue, startup-logo skipping, camera
  distance/free camera, separate music/effects/cry volume, reduced bright filters
  and camera shake, and higher-contrast dialogue.
- Saves: five card slots, ordinary-save backups and restore, and optional
  experimental recovery snapshots. Preserve slot 1 and back up before restore;
  never autoload snapshots or substitute them for ordinary saves.
- Gameplay/cheats: catch multiplier/guaranteed catch, Shadow snag retry,
  purification speed, HM forgetting, EXP multiplier/shared EXP, infinite items,
  money/coupons never decreasing, disabling Poke Spot encounters, and a live
  walk-through-walls switch.
- Companion: party and battle details, move effectiveness, Shadow tracking,
  money/coupon actions, heart gauges, and guarded Pokemon editing.

## Release acceptance

Each advertised setting needs a persisted value, an effective runtime path, an
original/off baseline, an observed effect in its relevant game context, and a
clear restart/live-application rule. A checkbox or a unit test alone is not
gameplay verification. Mark unverified or partially verified options as previews.

Priority scenarios:

1. Confirm physical gamepad setup, reconnect behavior, keyboard navigation, and
   launcher usability on the target Mac; distinguish guides from game prompts.
2. Confirm text speed retains dialogue choices, waits, and confirmation; startup
   skip must preserve resource initialization and normal movie cleanup.
3. Exercise real snag attempts (including no balls), purification methods, HM
   forgetting, purchases/coupon spending, item use, Poke Spots, and actual EXP
   rewards with participating/nonparticipating, fainted, and ineligible Pokemon.
4. Verify save edits are refused in battle, invalid stats are rejected, and edits
   persist through an ordinary save and fresh-process reload. Use backup copies.
5. Exercise battles, menus, cutscenes, shadows, framebuffer effects, and map
   changes under widescreen/60 FPS. Check audio and game speed against original.
6. Confirm cheats default off, preserve unrelated settings, and disable cleanly.
   Test supported combinations; document limitations such as falling through
   nonwalkable areas with walls disabled.

## Gaps to scope after the current reliability work

- PKHeX-compatible `.xk3` export/import with record validation, preview, explicit
  apply, battle restrictions, and backup/recovery behavior.
- Actual controller glyph replacement if desired: current reference guides do
  not implement it; identify asset provenance and per-screen coverage first.
- An in-game settings/pause overlay and live toggles for options that can safely
  change while running; current settings generally apply on the next launch.
- Context-specific HUD placement to replace overlapping widescreen edge rules.
- A player-readable compatibility/verification list and reproducible diagnostic
  export that excludes private game data and saves by default.

These are follow-up scopes, not implemented promises. Do not add 120 FPS,
uncapped modes, general-purpose cheat-code loading, randomizers, or other large
features to the advertised list without implementation and relevant validation.
