# Testing and diagnosis

There are several independent questions to answer: did translation succeed,
does the module ABI load, does the machine boot, does the feature run, and does
the game behave correctly? Use a test that answers the question you are asking.
A green result at an earlier layer cannot answer the later ones.

## Test layers

| Check | Inputs | What it establishes |
| --- | --- | --- |
| Portable suite | Source and nonrecursive ModernGekko checkout | Selected settings/save/projection/hook contracts and synthetic package rollback |
| Range audit | Supported DOL and pinned symbol map | Reproducible direct-branch range metadata |
| Native probe | Locally compiled game module | Descriptor compatibility and five translated `abs` cases |
| Headless smoke | Extraction, module, runtime | Core boot flag, advancing frames, native activity, clean exit |
| Graphical smoke | Same, usable graphics setup | Those checks with a renderer and optional capture |
| Controlled gameplay | Relevant private save/state and input | Observed behavior for that scene/action/configuration |
| Device/playthrough testing | Target hardware and broader progression | Evidence beyond the opening and software-rendered environment |

## Disc-free checks

```sh
git submodule update --init lib/ModernGekko
python3 scripts/check_portable.py
```

The runner uses Python unittest, Bash syntax checks, four C tests (`camera`,
`enhancements`, `gameplay`, `camera_ranges`), and three C++ tests (`settings`,
`saves`, `widescreen`). Build products go to `build/portable-tests`. Packaging
tests use synthetic files and mocked subprocess calls; they do not run macOS
binaries or codesigning.

There are useful tests outside that runner. `hook_registers_test.cpp` exercises
the preservation policy. `settings_retina_test.py` uses a built launcher and
Pillow to compare captures and injected mouse events at 1x/simulated 2x. Neither
should be silently counted as run just because the portable suite passed.

The GitHub workflow runs the portable suite without private game inputs. Check
the actual hosted run for the commit being discussed; a workflow file existing
in the tree is not a passed CI run.

## Reading smoke output

```sh
./xd smoke --headless --graphics Null --seconds 30
./xd smoke --seconds 30 --screenshot
```

The wrapper creates a timestamped directory under `build/smoke`, launches the
runtime with automation enabled, samples `status.txt`, optionally requests a
screenshot, then terminates the process and waits for shutdown. It writes
`runtime.log` and `result.json`.

The pass predicate is specific: native dispatches greater than zero, more than
one observed frame, at least one `booted=1` status sample, and exit code zero.
It does not require useful visual output, correct audio, a particular scene,
zero rejected chunks, or acceptable speed. Those are additional observations
to inspect and report. A headless/Null pass is useful for CPU boot investigation,
not evidence of correct graphics.

## Counter units

The pinned core prints a shutdown line containing these fields:

| Field | Interpretation |
| --- | --- |
| `native` | Module dispatch calls completed by the core |
| `fallback` | Interpreter fallback steps counted in the execution loop |
| `native_exc` | Native exception signals handled in that loop |
| `hook_fb` | Calls to the generated instruction-fallback callback |
| `smc_failed` | Failed code chunks tracked at shutdown |
| `verifications`, `reverify_events` | Code-validation activity |
| `bursts`, `cycles` | Native burst count and charged-cycle accounting |

`fallback` is not a complete count of instructions executed by the fallback JIT.
`native` is not an instruction count. One dispatch can represent multiple guest
instructions, while `hook_fb` counts a different event. Dividing native by native
plus fallback produces a number, but not a defensible native coverage percentage.
Likewise, zero `smc_failed` at shutdown does not prove no earlier invalidation,
fallback, or behavioral error occurred.

For comparisons, record counters with elapsed time, delivered frames, scene,
backend, hardware, active settings, and commit/pins. Enabling interpreter ranges
changes the execution mix by design. An increased fallback count can be the
cost of making a previously skipped hook reliable.

## Tracing dispatch

The pinned core can write sampled dispatch data when
`STATICRECOMP_TRACE_FILE` names a local output. The CSV records dispatch count,
PC, LR, CTR, CR, timebase, and PowerPC downcount. Its native-loop sampling interval
is coarse; it is not an every-instruction trace. `STATICRECOMP_DISPATCH_SAMPLES`
enables another sampled-PC collection path. Inspect the pinned implementation
before relying on environment flags after a dependency update.

Keep traces under ignored build output. They can reveal paths and machine/game
state. More tracing also changes runtime cost, so compare performance with
equivalent instrumentation and don't benchmark a trace-heavy debug run against
an uninstrumented baseline.

## Controlled in-game experiments

The historical [`run.sh`](../tests/ingame/run.sh) workflow uses a private saved
state and Linux/Xvfb setup. [`control.py`](../tests/ingame/control.py) submits
runtime automation commands such as pad frames, memory reads/writes, screenshots,
and explicit save/load-state requests. These are powerful test tools, not public
fixtures or a guarantee that the same setup exists on a fresh machine.

The current `run.sh` enables every gameplay option, uses a fixed software-Vulkan
driver path and display, and selects `build/enhancements/user` rather than the
normal development profile. It also recreates its automation control directory.
Read those choices before running it. It is useful for the original broad
integration exercise; adapt a private copy or equivalent command for a controlled
one-option comparison. Its default command is not an original/off baseline.

A useful feature test starts from a known scene, with an ordinary save backed
up, and changes one option. Compare original/off and enabled behavior from an
equivalent starting point. Report the exact action and expected observable
difference. For an item cheat, check the count before/after actual use, not merely
that the hook registered. For an EXP multiplier, a reward-step hook hit is weaker
evidence than the resulting distribution and level/stat changes.

Use later-game situations for snagging, purification, purchases, Poke Spots,
and real rewards. The opening VR battle cannot validate all of them. Use explicit
state loading only as a test fixture and keep it separate from disk-save claims.

## Diagnosing common failures

**A build passes but there is no native activity.** Check module loading, ABI,
game identity, dispatch coverage, code verification, and whether the run ever
reached the relevant executable region. Keep the runtime log, not just compiler
output.

**An option saves but has no effect.** Follow it through INI parsing, environment
export, descriptor registration, fallback range selection, actual callback hit,
and value transformation. The JIT hook-skipping problem means registration alone
is not enough. Also check caller filters and whether game code overwrites the
changed data later in the frame.

**A chunk fails verification.** Verify the original DOL and inspect active code
patches/workarounds before changing expected hashes. A hash mismatch may be
correctly preventing an obsolete translation from running. Don't accept modified
bytes just to make the failure counter disappear.

**Text has missing letters.** Check the dedicated GXXE01 texture-cache setting.
XD updates font textures in place; the project explicitly requests full hashing
with `SafeTextureCacheColorSamples = 0`. This is a rendering/cache issue, separate
from message reveal speed or launcher font rendering.

**Widescreen breaks shadows or copies.** Check projection/pass classification.
Orthographic does not mean UI in XD. For clipped menu models, inspect viewport
and scissor together; for overlapping battle HUD, inspect batch edge placement.

**60 FPS changes apparent game speed.** Separate delivered presentation rate
from VI/elapsed time, whole-game fast-forward, battle speed, and per-scene clocks.
Compare real-time walking, camera blends, audio pitch/rate, prompts, and battle
results. A doubled presentation count alone does not close the timing test.

## Reporting results

Include commit and dependency pins, platform/architecture/GPU/backend, input DOL
identity, active settings, starting scene, actions, elapsed time/frame evidence,
counters, and clean-exit status. State which tests were actually run. Keep game
inputs, generated code, saves, asset-bearing captures, and private profile data
out of public issues. A text description with a sanitized log is often enough
to identify the next measurement.
