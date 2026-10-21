# Rendering and time

Widescreen, presentation rate, and game speed change different parts of the
system. The implementation keeps separate settings because combining them into
one “performance mode” would hide which behavior changed.

| Setting | Main mechanism | What still needs checking |
| --- | --- | --- |
| Widescreen | Camera aspect data plus renderer/UI correction | Scene ownership, HUD, cutscenes, Mac backend |
| 60 FPS preview | XD presentation lock-rate and countdown hooks | Scene-specific update cadence and delivered frames |
| Whole-game fast-forward | Runtime emulation-speed configuration | Audio/input behavior at the chosen speed |
| Battle speed | Battle waits and selected update deltas | Synchronization and effects on shared render modules |

## Widening the world camera

`widen()` in [`camera.c`](../frontend/camera.c) follows the game's camera object
and checks its type and viewport. Small portraits should retain their original
framing. A qualifying full-screen camera must have one of the known original
aspects, approximately 1.18 or 4:3. The hook multiplies its aspect by 4/3 and marks
the camera dirty so the engine rebuilds its matrices.

Restricting accepted original aspects also avoids repeatedly widening an
already widened camera. This matters because a camera can pass through the hook
more than once, including after an explicitly requested state load. Vertical
FOV stays unchanged. The generic runtime widescreen hack remains disabled.

The checks are heuristics for the supported executable, not proof that every
future qualifying camera is a world camera. Scripted cameras, battle shots, and
transitions need their own coverage. The recovered field and battle camera
contracts are described in [decomp integration](decomp-integration.md).

## Why UI correction cannot mean “scale orthographic passes”

XD draws flat sprites and text using a mirrored perspective projection. Its
orthographic passes include framebuffer copies and shadows. Applying a broad
orthographic UI rule corrupted shadows in earlier local checks.

[`widescreen_policy.hpp`](../frontend/widescreen_policy.hpp) recognizes the flat
UI projection from two-component positions, the signs of projection terms,
near-zero offset terms, and an original 4:3 ratio. The renderer correction in
[`widescreen.hpp`](../frontend/widescreen.hpp) also requires the perspective
projection type and game/option guards.

For this UI, the horizontal projection row is multiplied by the UI size and,
when widescreen is active, by `4:3 / 16:9 = 0.75`. The vertical row gets the UI
size only. This keeps centered UI proportions while the world view widens.
Fullscreen solid surfaces detected from transformed quad corners are excluded
where needed so fades continue to cover the scene. This is a bounded vertex-batch
test, not semantic knowledge of every menu element.

The edge-placement preview estimates a batch center and shifts the horizontal
projection toward an edge. A batch is not a logical widget: unrelated elements
can share one, while pieces of a single widget can occupy different batches.
That explains the observed battle-menu overlap and why per-menu ownership is a
better long-term basis for edge placement.

`widescreen.cmake` compiles a modified copy of `VertexManagerBase.cpp` from ignored
build output. The pinned upstream file stays unchanged. When updating the pin,
inspect both the insertion point and the lifetime of projection constants;
matching a source fragment is only the first check.

## Menu models have their own viewport

Party/summary portraits are 3D models inside UI rectangles. Scaling flat sprites
does not move their viewport or scissor rectangle. A return hook on
`GScameraSetViewport` adjusts the menu-model rectangle only for the two known
menu setup caller ranges. It scales around the original screen center and
updates clipping where enabled.

This is separate from world-camera aspect changes. Indiscriminately widening
small model cameras can change their fit, while changing only the viewport can
leave the scissor cropping the model. Test both the flat frame and the portrait
inside it, including two-model layouts and UI size endpoints.

## VI ticks, frames, and seconds

In the recovered video code, elapsed OS ticks are converted into VI periods.
The rendering delta can therefore be about two VI periods at a nominal 30 Hz
presentation rate or one at 60 Hz. A function named “frame time” is not
necessarily seconds or a count of host window updates.

The retail video state at `0x804E6BA8` has these relevant fields:

| Offset | Meaning |
| --- | --- |
| `+0x59` | VI rate |
| `+0x78` | Last elapsed render time in VI periods |
| `+0x88` | Presentation lock rate |
| `+0x8C` | Remaining lock countdown |
| `+0x8D` | Lock-active flag |

`GSgfxVideoGetLastRenderTime` returns zero when rendering is paused. With the
lock-active flag set it returns measured elapsed time; otherwise it uses the
synthetic `lockRate + 1`. Clearing lock-active to “unlock FPS” would therefore
also alter time accounting. `timeGetLastFrameTime` rounds the render delta;
`timeGetLastFrameSec` divides it by the VI rate and respects game pause.

## The 60 Hz presentation hook

The mod changes requests to `GSgfxVideoSetLockFrameRate` so the lock rate becomes
zero. Before retrace it clears the lock rate/countdown bytes while retaining the
active flag, and only under the expected 60 Hz/active-lock conditions. It leaves
the VI clock, elapsed-time calculation, and audio rate intact.

In the game's scheduler, a nonzero countdown delays presentation. A lock rate
of one normally skips a retrace after a successful presentation; zero permits
each retrace. It does not produce a frame if no buffer is ready. The earlier lab
comparison measured 62 presentations over 62 VI ticks in preview mode and 32 over
65 in original mode. That is evidence about that scene's presentation cadence,
not proof that every animation, effect, or cutscene is correct at 60 Hz.

## Battle speed has several clocks

The current mod scales the render-module post-update delta while battle is
active, divides battle wait arguments with ceiling, and scales the render-time
getter for the move-sequence updater's caller range. These hooks address
different consumers.

The important unresolved issue is the breadth of the module hook. The recovered
`GSgfxRenderModuleDoPostUpdate` ticks registered modules an integer number of
times and calls their post-update methods. Scaling its delta can affect every
registered consumer, not just Pokémon model animation. Fractional speed can also
quantize because the tick loop does not accumulate arbitrary fractional ticks.
The callback's name `battle_model_delta` is narrower than that effect.

Battle waits use render-time units; move-sequence timelines use seconds; cameras
and particles have additional update paths. Dividing a wait alone can advance a
script before its animation completes. Scaling a shared seconds getter globally
can speed menus and field camera blends. The next correctness step is tracing
registered consumers and comparing camera, effect, audio, and gameplay outcomes.

Move bytecode lengths are not durations. A sequence advance of 1, 2, or 5 can be
the number of command bytes consumed. Do not accelerate battles by shrinking
those values or skipping commands; that changes ordering and can change results.

## Text rendering and reveal mode

The instant-text hook writes `MsgTask + 0x44`. The decomp calls this field
`fontSelection`, but its value is passed as the reveal mode to `_msgMainSub`.
A nonzero mode suppresses the per-glyph stop while control-code handling remains.
The byte named `immediate` at offset `+2` controls glyph shadow rendering instead.
Changing the hook to `+2` based on the English field name would be a bug.

The current implementation touches active message tasks. A narrower policy
could preserve/restore the original mode or target eligible dialogue calls.
Test choices, page breaks, embedded waits, reused tasks, and sound behavior.
Instant reveal must not become automatic confirmation. Fast text uses a separate
timing multiplier and deserves separate tests at both presentation rates.
