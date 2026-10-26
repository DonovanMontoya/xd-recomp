# Performance investigation, 2026-10-22

The measured startup slowdown was CPU-bound runtime overhead. Reducing internal
resolution and anisotropic filtering did not restore normal game time. Replacing
the forced-fallback range scan with a binary lookup restored approximately 60 FPS
and 100% game speed in the same startup scene, with enhancements retained.

## Machine and comparison

Local machine: Apple M4 Max, 14 CPU cores, 32 GPU cores, 36 GB RAM; macOS 27.0.1.
The test used the installed Galeforce runtime, Metal, retail USA GXXE01, and the
same locally built game module. The original DOL SHA-1 was verified as
`ff9e752ead9914af0b363ae6c831a34ccce189d2`. No module rebuild was needed.

The saved player settings were 4x internal resolution (2560x2112), 2x anisotropic
filtering, VSync off, 60 Hz preview, widescreen, shared EXP, and Companion enabled.
Internal resolution and anisotropic filtering are separate settings.

Each process used a scratch profile under ignored `build/perf`, copied settings
and memory-card data, and the runtime's automation protocol. The installed app
and player profile were preserved. These are windowed Metal measurements,
not headless or Null-renderer results.

The health-and-safety screen is a repeatable, static 60 Hz scene. Medians below
come from status samples every 0.5 seconds, excluding startup. The optimized
sample interval ends before navigating away from that screen.

| Runtime/settings | Median FPS | Median game speed |
| --- | ---: | ---: |
| Installed, 4x resolution / 2x filtering | 43.72 | 72.96% |
| Installed, 1x resolution / 1x filtering | 42.91 | 71.59% |
| Installed, enhancements disabled, 4x / 2x | 59.94 | 99.95% |
| Binary range lookup, enhancements enabled, 4x / 2x | 59.94 | 100.00% |

The first row covers wall seconds 20–100; the second and third cover 20–45;
the fourth covers 22–32. These are short sequential comparisons on a working
desktop, not a controlled thermal benchmark. Screenshot capture, sampling,
transitions, and compilation cause occasional outliers. FPS status is a rolling
metric, not an individual frame-time trace. Do not infer 1% lows or physical
input latency from these samples.

The final build, including the hook filter below, also delivered 59.94 FPS and
99.97% median speed over a separate 45-second cold boot (samples after second 20).

## Lab gameplay comparison

A copied ordinary memory-card save was read through the title menu and loaded
into the lab. A private snapshot of that scene then supplied a repeatable input.
Screenshots confirmed the lab for the control, final build, and JIT comparison.
All rows use Metal; 4x / 2x means internal resolution / anisotropic filtering.

| Lab runtime/settings | Median FPS | Median game speed |
| --- | ---: | ---: |
| Unmodified matching runtime build, 4x / 2x | 34.94 | 58.42% |
| Binary range lookup, 4x / 2x | 50.95 | 85.12% |
| Binary range lookup, 1x / 1x | 50.83 | 84.97% |
| Range lookup plus hook filter, 4x / 2x | 54.61 | 91.18% |
| Matching runtime's Dolphin JIT mode, callbacks disabled, 4x / 2x | 59.94 | 100.00% |
| Final static build, original 30 Hz scheduler, 4x / 2x | 29.97 | 100.00% |

Samples are after wall second 20; runs lasted 45–50 seconds. The final filter,
JIT, final startup, and original-rate runs were muted. Muting retains the audio
backend and timing. The control was a relink-compatible existing local runtime
build, not the installed app. Occasional desktop/compiler activity makes these
approximate results; the final comparison runs did not compile concurrently.

The snapshot contains widened camera data and the 60 Hz lock state. The JIT run
uses `MODERNGEKKO_STATICRECOMP=0` and no enhancement callbacks; it retains that RAM
state. It is an embedded JIT diagnostic, not a measurement of a separate stock
Dolphin application or proof that JIT supports these enhancement callbacks.
It establishes that the same renderer can deliver the lab at full speed.

For the original-rate diagnostic, `XD_60FPS=0` disables the preview hooks. The
snapshot's saved lock data is restored to `lockRate=1`, `lockCount=0` at
`0x804E6C30`, leaving lock-active and all clocks intact. This changes guest data
only in the scratch process. It verifies the original scheduler's cadence in
that scene, not a fresh-process launcher toggle or full timing correctness.
The original-rate setting is the useful temporary choice for normal game time;
60 Hz remains a preview with a measured CPU limit in this lab.

An attempted installed-app lab comparison silently returned to startup instead
of restoring the experimental build's snapshot. Its apparent 46 FPS result was
discarded. The same applies to the first JIT attempt using that installed
binary. A successful process launch and `booted=1` do not establish state restore
or scene equivalence. Always verify the rendered scene when comparing snapshots.

## Why the slowdown exceeded what FPS suggested

Game speed measures the rate of the virtual console clock. At 73% speed, one
second of game time takes about 1.37 real seconds. The 60 Hz presentation preview
can therefore show roughly 44 FPS while the whole simulation also advances
slowly. FPS alone does not distinguish this from normal-speed low-rate rendering.
The runtime title now shows both FPS and game-speed percentage when enabled.

## Root cause and bounded fix

Commit `e017001` added camera hook/caller interpreter ranges so enabled hooks
remain observable through fallback execution. The tested option combination
produced 55 ranges, with 44 disjoint intervals after merging, covering 45,560
guest bytes. These correctness ranges must remain covered.

RecompCore's native burst checks `FastDispatchableAt()` after every translated
dispatch. With forced ranges present, its path calls
`IsForcedFallbackAddress()`, which scanned the entire range vector. This makes
even native code outside those ranges pay repeatedly for every enabled range.

A five-second macOS `sample` capture recorded 1,318 of 3,348 CPU/GPU-thread
samples directly in `FastDispatchableAt()` (39.4%). Inspection of the pinned
implementation identifies the linear range scan on that path. This percentage
describes sampled thread time, not a count of game instructions.

[`fallback_ranges.hpp`](../frontend/fallback_ranges.hpp) sorts and merges the
union once after configuration parsing, then uses `upper_bound` for membership.
[`performance.cmake`](../frontend/performance.cmake) compiles modified copies of
the integration units under ignored build output. Upstream files remain
unchanged. Range endpoints retain their half-open semantics; overlaps,
duplicates, arbitrary byte boundaries, and user ranges remain equivalent.

This changes lookup overhead only. It retains hook bodies, native/fallback
eligibility, instruction fallback, code verification, register handling, VI
clock, cycle charges, audio rate, MMU behavior, and the game's single-thread
compatibility setting. It does not make the hooks disappear to gain speed.

The lab sample exposed another cost: repeated unordered-map probes in
`ModManager::Dispatch()` and `HandlesAddress()` even when no hook exists at the
address. [`hook_filter.hpp`](../frontend/hook_filter.hpp) supplies a 512-byte
address filter populated during registration and cleared on unload. A negative
result skips those probes; a collision executes the original lookup. Dynamic
pending-return checks remain separate, and the first dispatch still emits
`runtime_start`. `hooks.cmake` applies this to its existing generated loader copy.
The filter reduces overhead without dropping hooks or changing other mods'
register restoration rules.

## Further dispatch work and uncapped headroom

The next profile sampled the already optimized runtime with dispatch-site
sampling enabled. Of 3,236 CPU/GPU-thread samples, 208 were directly in
`FastDispatchableAt`, 82 in `ResolveNativeAddress`, 119 in mod dispatch, and 52
in hook-address lookup. Translated OS/context-switch and graphics chunks were
also prominent. These are sampled host costs, not execution percentages.

The native burst now retains its direct chunk lookup when a module has no REL
metadata, even with forced ranges configured. Previously any forced range
selected the general relocation-resolution path. REL-bearing modules keep that
path. The verified/unverified/failed chunk checks remain intact.

A 2 KiB filter hashes 64-byte pages covered by forced ranges. Negative results
skip the binary search; collisions and partial pages still use the exact
predicate. Large user ranges saturate the filter, preserving correctness with
bounded storage and construction work. The filter is local to `Run()` and built
once from the immutable ranges, without shared caches or guest-memory changes.

An isolated local lookup benchmark used the active enhancement ranges and the
sampled hot dispatch addresses. Across three alternating pairs, 68 million
queries took about 0.283 seconds with binary search alone and 0.112 seconds with
the page filter, with identical results. This is approximately 2.5 times faster
for that lookup workload; it is not a 2.5-times game-speed improvement.

Uncapping the scratch profile's host speed limiter exposes CPU headroom while
leaving guest clocks and cycle accounting intact. In the same lab snapshot,
the embedded JIT diagnostic reached a median 123.09 FPS / 205.47% speed over
wall seconds 22–45. It still had enhancement callbacks disabled as described
above. The static path remained near or below real time. Reaching a 60 FPS cap
therefore does not establish parity with JIT, much less a performance advantage.
Uncapping is a diagnostic setting only, not a shipped frame-rate option.

A later uncapped static run with enhancement callbacks disabled also restored
the lab and measured 60.01 FPS / 100.05% speed, using the rebuilt Apple Clang
module described below. Removing callbacks after the lookup fixes therefore
did not recover JIT-like throughput in that run. The sequential measurements
do not isolate compiler, scheduler, cycle-model or native-boundary costs; the
remaining difference must not be attributed solely to enhancement hooks.

A separate module experiment translated the verified DOL into 512-instruction
chunks instead of 4,096, using the pinned translator's existing environment
option. It built with strict floating point and ThinLTO, passed the native ABI
and leaf-function probe, restored the lab, and ended with `smc_failed=0`.
It did not show a clear gameplay gain and is excluded from the normal build.
The experiment and its generated game code remain private ignored build output.

Later sequential runs varied substantially as other desktop work competed for
the machine. They do not justify a precise incremental gameplay improvement
for the direct path or page filter. The isolated lookup result supports the
reduced lookup cost; a quiet-machine comparison across several gameplay scenes
is still needed to measure the total benefit. The large remaining JIT gap
requires improving translated code and its runtime boundaries, rather than
assuming static compilation alone guarantees faster execution.

The four later runs in before/after/after/before order produced lab medians of
43.00, 55.11, 55.88, and 54.70 FPS respectively. The low first control and the
later recovered control illustrate the interference. The later control and
both updated runs suggest a modest benefit, not a large speedup.

## Integer code generation

The portable C backend emitted PowerPC `cntlzw` as a loop over the input bits.
The host compiler retained this loop at `-O2`. The XD translator integration in
[`codegen.cmake`](../frontend/codegen.cmake) emits a guarded `__builtin_clz`
for GCC/Clang, retaining the original loop for other compilers. The zero guard
preserves the PowerPC result of 32 and avoids undefined builtin behavior.
On the tested Apple Silicon compiler this becomes one `clz` instruction.
Register destinations, record-form flags, XER, guest PC and cycle charges stay
unchanged. The patched emitter is compiled from a generated copy; the pinned
DolRecomp submodule stays unchanged.

Retranslating the verified game produced 690 changed operations. Removing only
the added conditional builtin blocks made every generated C file identical to
the prior translation; the generated header was already identical. This is a
host-code optimization, without altering executable bytes in guest RAM.

`./xd translate` now incrementally rebuilds the translator before consulting
its input stamp. The existing DOL-plus-translator hash invalidates old generated
code, and the packaged application's existing tool hash changes its module
build ID. Existing installed apps/modules are not updated by these source edits;
the game module must be rebuilt to receive this optimization.

With the updated runtime held constant, an Apple Clang `-O2` / ThinLTO module
comparison in before/after/after/before order measured 58.33, 59.43, 59.53, and
59.43 FPS, or 97.15%, 99.31%, 99.41%, and 99.36% game speed. Samples are after
wall second 22 in 45-second muted, uncapped lab runs. The recovered final control
overlaps the updated module, so these runs do not establish a large total
gameplay gain. The improved instruction selection is confirmed in assembly.
Both module variants differ from the installed module's bundled LLVM 23 build;
do not attribute their entire difference from the earlier 54.61 FPS result to
this instruction change. Their emitted C/header comparison above establishes
the source-level scope of the experiment.

## Execution accounting

The startup baseline shut down with `native=1484650377`, `fallback=1769194`,
`native_exc=200865`, `hook_fb=16446571`, and `smc_failed=0`, after 100 wall
seconds including startup. The optimized navigation session reached the title
and menus and shut down cleanly with `native=3242348739`, `fallback=5720858`,
`native_exc=1253589`, `hook_fb=71185376`, and `smc_failed=0` after 180 wall
seconds. These sessions differ in duration and navigation; their totals are
execution evidence, not a before/after workload ratio.

Native dispatches, interpreter steps, generated instruction fallbacks, and
exceptions are different units. Dividing these counters does not establish a
percentage of statically recompiled instructions or CPU time. Disabling the mod
still leaves generated instruction fallbacks; `fallback=0` alone does not mean
all instructions executed through native translations.

The final lab comparison ended cleanly with `native=763558846`,
`fallback=1514009`, `native_exc=286097`, `hook_fb=9722272`, and `smc_failed=0`.
The original-rate lab run ended with `native=845900195`, `fallback=724816`,
`native_exc=165306`, `hook_fb=5729659`, and `smc_failed=0`. No native-dispatch
shutdown counters are expected in pure JIT mode. Raw local samples, logs, private
snapshots, and screenshots remain under ignored `build/perf`; none are fixtures
or distributed game assets.

## Verification and remaining work

The portable suite includes a range-union equivalence test against the original
linear predicate. It probes endpoints and neighboring bytes, empty/invalid
ranges, overlaps, adjacency, duplicates, 32-bit extremes, and randomized ranges.
The same test passed with AddressSanitizer and UndefinedBehaviorSanitizer on Mac.
Page-filter cases include hash collisions, page wrap, saturation, byte boundaries,
and randomized exact-union comparisons. A local harness also extracted the old
and configured native-burst predicates and compared them on modeled chunk tables,
forced ranges, REL/non-REL branches and verified/failed/unverified states under
both sanitizers. This is predicate validation, not a boot of a REL-bearing game.
The address-filter test checks initialization, collisions, clearing, and absence
of false negatives. The portable suite configures and compiles the actual loader
patch, then checks XD/other-mod register rules, replacements, unhooked startup
callbacks, filter collisions, stack matching, nested returns, unload, and reload.
The filter and real-dispatcher tests also passed under both sanitizers.
Generated runtime sources compiled and linked locally using the existing runtime
build's dependencies. The compared runtime source files match the superproject's
pinned RecompCore commit `10f7ac4fe48f74485fbc161ebf4d67242e11e671`.

The synthetic integer test invokes the patched emitter, compiles its output,
and executes zero, every bit boundary, and randomized inputs with aliased and
distinct source/destination registers, both record modes and both XER SO values.
It compares the full CPU state with the reference result. Both the builtin and
portable-loop branches passed under AddressSanitizer/UndefinedBehaviorSanitizer.
The patched translator's 20 local tests passed, including generated-code
compilation and the new instruction-execution test. One initial codegen check
could not find Ninja in a nested configure; it passed when rerun with the same
tool directory on PATH. The full portable suite passed locally. Hosted CI was
not run as part of this investigation.

A final muted, capped integration run cold-booted the rebuilt module on Metal,
showed the startup screen at 59.94 FPS / 99.99% median speed (wall seconds 22–48),
then restored the lab and opened its menu via controller automation. Screenshots
confirmed both scenes and the rendered menu. Shutdown recorded
`native=1629728874`, `fallback=2244589`, `native_exc=349062`,
`hook_fb=36040247`, and `smc_failed=0`. The short post-restore field/menu interval
varied around 55–57 FPS; it is not a steady-state 60 FPS result. The state-load
transition briefly invalidated the rolling speed metric and is excluded from
performance conclusions. A later optional input command arrived after the
80-second test process had exited; it provides no additional input evidence.
These checks establish local boot, restore and menu progress, not a full
playthrough or physical input-latency measurement. Installed files and the
player profile were preserved.

The dependency game profile deliberately sets `CPUThread=False` for a known
later-scene crash and `MMU=True` for invalid-read prevention. The sample confirms
a combined CPU/GPU thread. A machine with many idle cores can still be limited by
that thread. Do not remove these compatibility settings merely to raise FPS.

Remaining validation includes broader field/battle/cutscene workloads,
individual delivered frame times, physical controller-to-display latency,
audio behavior under load, and broader enhancement combinations. Compare against
stock Dolphin on the same machine/settings as an additional diagnostic baseline.
Profile translated chunk dispatch, memory helpers, floating-point helpers, and
remaining host-call overhead before replacing larger systems. The fixed 60 Hz
lab still misses full speed, so the performance work is not finished.
The runtime also hashes game data during startup; this is a separate startup
cost, not evidence of steady gameplay stutter.

Keep static recompilation as the foundation. Improve measured bottlenecks and
replace selected console interfaces or translated routines as their contracts
become understood. The unfinished matching decomp can supply symbols and
individual recovered functions; a completed decomp is not a prerequisite for
this lookup fix or further runtime optimization. See
[architecture](architecture.md) for the CPU/hardware boundary.

## Native code and runtime work, 2026-10-22 follow-up

The next phase covers generated-code quality, runtime transitions and selected
native service replacements. These are incremental changes; the current build
still falls short of sustained full-speed 60 Hz gameplay in the measured lab.

### Changes retained

- Static hook range queries now use a sorted, deduplicated address index instead
  of scanning the hook and patch maps. Dynamic pending-return queries retain
  their existing behavior. The real patched loader tests cover range boundaries,
  nested returns, stack matching, unload/reload and startup callbacks.
- The USA `OSGetCurrentContext` entry at `0x800AB564` has a small native service
  implementation. It uses the existing memory helper, preserves host interception
  and charges the same three guest cycles. It changes neither the VI clock nor
  emulation speed. Module glue is copied and patched explicitly by
  `scripts/module_support.py`; local module builds and release support use the
  same preparation. Replacement-enabled builds retain their original dispatch
  path. Installer overlays include the new support script when needed, and
  bundled support changes invalidate the player-side module build ID.
- A local differential executable compared the original and updated retail
  modules on 20,000 complete CPU states, including intercepted and ordinary
  calls. All comparisons passed, also with the comparison harness under address
  and undefined-behavior sanitizers. The optional source is
  `tests/native_services_compare.c`; its private module inputs are not fixtures.
  Synthetic tests additionally cover register preservation and external reads.

No meaningful whole-game speed gain is established for this small service.
Initial paired 35-second lab runs gave 54.84 FPS before and 51.85 FPS after over
wall seconds 20–34. A subsequent control recovered to 54.49 FPS. Another run
interfered with the large module's link step and is excluded. These short runs
support correctness/progress checks, not a positive performance claim.

### Direct LLVM experiment

The pinned LLVM backend builds locally with LLVM 20.1.8. Its cold helper section
name needed an explicit Mach-O fix; the copied backend source uses
`__TEXT,__text` on Mach-O and retains upstream section names elsewhere.
Upstream sources and dependency pins are unchanged. Separate layout probes
matched all 50 CPU-state field sizes/offsets across DolRecomp, the pinned
GXRuntime and ModernGekko: 3,536 bytes in each.

The backend's local suite passed 29 of 30 tests directly. Its remaining assembly
contract check looked up AArch64 Mach-O symbols without their leading underscore.
The unchanged contract passed when rerun through a private objdump adapter that
corrected only that spelling. This is a test invocation correction, not evidence
of a game-level correctness proof.

A private mixed C/LLVM module tested 72 small, 128-instruction regions from three
measured hot areas. The original full C module remained the fallback and supplied
its full original chunk hashes. The native-region bridge verifies every covered
chunk and rejects forced ranges, intercepted addresses, relocated modules and
lockstep mode. A further conservative allowlist excludes regions containing
privileged, cache-control or other helper operations. The bridge is disabled by
default (`XD_ENABLE_LLVM_REGION_QUERIES=OFF`); enabling it alone does not provide
an LLVM game module. The companion, generated objects, derived inputs and
experimental module remain private under ignored build output.

Matched muted Metal runs used the same lab snapshot, 4x internal resolution,
2x anisotropic filtering and the 60 Hz/widescreen enhancements. The diagnostic
speed cap was removed only to expose throughput; guest timing stayed intact.
Over wall seconds 20–38:

| Module path | Median FPS | Median game speed |
| --- | ---: | ---: |
| Initial guarded LLVM subset | 35.12 | 58.78% |
| Same mixed module, LLVM disabled | 54.49 | 91.10% |
| LLVM subset with binary eligibility lookup and redundant preflight removed | 45.59 | 75.93% |

The initial run recorded 78,045,495 progressing native entries and 234,058,211
region queries. The revised run recorded 107,018,019 progressing entries and
213,928,893 queries. Both restored and rendered the lab, advanced frames and
shut down with `smc_failed=0`. Native/fallback chassis counters remained active;
these counters and the companion entry counts have different units and do not
establish a native-execution percentage. Scene progress and hash checks do not
prove complete semantic equivalence of the experimental backend.

This experiment is slower than the C control and is not selected by normal
builds or packaged into the installed app. Very small native regions and
repeated entry, materialization and safety checks dominate this subset. Earlier
512-instruction LLVM attempts spent minutes optimizing individual context-code
chunks and were stopped; the full game was not translated with LLVM. A useful
next experiment needs function-aware partitioning and fewer repeated boundaries,
with safe invalidation and interception coverage preserved. Simply enabling LLVM
or removing checks is not a validated optimization.

The full portable suite, expanded packaging/rollback checks and sanitizer checks
passed locally. Hosted CI, full LLVM translation, broad gameplay equivalence and
physical input latency remain unverified. The installed app and player profile
were preserved; all game sessions used the runner's `--mute` option.

After disabling the experimental query bridge, the final default-path runtime
was rebuilt and tested with the updated C module. A muted, capped 90-second
Metal session cold-booted at a median 59.94 FPS / 99.96% game speed (wall seconds
22–48), restored the lab snapshot, and opened the game menu through controller
automation. Screenshots confirmed startup, restored field and rendered menu.
The lab/menu interval (wall seconds 60–88) remained at 53.23 FPS / 89.14% speed;
startup speed is not representative of gameplay. Shutdown recorded
`native=1725405642`, `fallback=2619992`, `native_exc=458175`,
`hook_fb=46041979`, and `smc_failed=0`. The state-load metric discontinuity is
excluded. The game was stopped after the check. No installed app update, public
artifact, commit, push or hosted CI result is implied by these local checks.

## Direct cross-chunk calls, 2026-10-22 second follow-up

### Finding

The translator emitted every guest `bl` to another 16 KiB chunk, and every
return, as an exit to the runtime dispatcher. The lab ran about 19 million
native dispatches per second. Each one repeated the dispatcher's eligibility,
hook, cycle and exception checks, then re-entered a chunk through its address
switch. In a 10-second `sample` of the lab, dispatcher and hook bookkeeping
(`Run`, `chassis_dispatch`, `ModManager::Dispatch`/`HandlesAddress`,
`IsHostCallAddress`, fallback-range lookup) took about 18% of the CPU/GPU
thread. The pinned translator already contained a direct-call form, but
upstream gated it off because it bypasses those dispatch-time checks.

### Change

Direct calls are now enabled with a runtime-maintained gate. Generated code
calls a known chunk directly only when `xd_direct_ok()` passes for the target
chunk, and resumes at the continuation only when it passes again for the
caller's chunk. Otherwise it takes the original return-to-dispatcher path.
The check requires all of:

- an open gate byte for the chunk. The runtime opens it only while the chunk
  is SMC-verified, has no host-call address (hook, patch or queued return
  hook), overlaps no interpreter-forced range and has no idle-skip address.
  REL-bearing modules, lockstep verification and dispatch tracing keep every
  gate closed;
- no pending synchronous exception in Dolphin's exception word;
- the existing loop budget (`DOLRECOMP_C_LOOP_CYCLE_BUDGET`, 256 cycles);
- remaining scheduler slice, which the dispatcher now passes in the reserved
  `cycle_budget` field before each dispatch, matching its own
  `ppc.downcount > 0` check.

Gate bytes change at the same points as chunk state: verification, failure,
icache invalidation, cache clear and REL remapping. A host call handled by the
dispatcher closes the chunk containing the link register before and after the
call, covering return hooks queued there. Unknown changes close all gates
until the next burst recomputes them. Gates start closed. A module loaded by a
runtime without this integration therefore behaves as before. The module
publishes its gates only if the translator's chunk order matches the
descriptor's chunk table.

Implementation:

- [`codegen.cmake`](../frontend/codegen.cmake) patches copies of the emitter
  and pipeline. The pipeline also writes `generated_direct_chunks.inc`.
  `XD_DIRECT_CALLS=0` at translation time restores the old form for
  comparisons.
- [`direct_calls_module.h`](../frontend/direct_calls_module.h) holds the
  gates. `scripts/module_support.py` adds it to the module glue and exports
  `xd_direct_calls` (also through the Linux version script used by CMake and
  Galeforce builds).
- [`direct_calls.hpp`](../frontend/direct_calls.hpp) contains the runtime gate
  state. [`performance.cmake`](../frontend/performance.cmake) patches copies
  of the core units.
- Replacement-enabled builds compile the direct path out.
- The same module preparation writes a GameCube copy of GXRuntime's
  `core/cpu.h` that skips the Wii MEM2 fast path. Any `0x9xxxxxxx` access
  still reaches the external MMU path, so results are unchanged.

Upstream submodules remain unmodified.

A theoretical difference remains: the dispatcher's post-`mtmsr` interrupt
check is not repeated at a direct-call target, as it is not repeated inside a
chunk either. A call's continuation is never preceded by `mtmsr`. A function
entry preceded by one would need a function that ends in `mtmsr` instead of a
branch.

### Measurements

All rows use muted Metal, 4x internal resolution / 2x anisotropic filtering,
the 60 Hz and widescreen enhancements, the 9 XD hooks from a camera mod built
from this tree, and the lab snapshot. The speed cap was removed only to expose
headroom. The rows come from sequential 55-second runs in interleaved order
(samples after wall second 22) on a quiet machine:

| Module | Median FPS | Median game speed | Native dispatches |
| --- | ---: | ---: | ---: |
| Previous C module (no direct calls) | 59.06 / 58.42 | 98.6% / 97.7% | 1.03 / 1.02 billion |
| Gated direct calls | 75.67 / 73.85 | 126.4% / 123.2% | 0.48 / 0.48 billion |
| Gated direct calls + GameCube memory path | 76.67 / 79.44 | 128.2% / 132.8% | 0.47 / 0.51 billion |

Across equal run lengths, completed guest cycles rose from about 23.0 billion
to 29.1–30.9 billion. Earlier runs while other desktop work was competing
showed the same ordering with smaller margins: 89.5% against 82–84% with mods,
and 88–90% against 81–82% without them. An ungated experiment (no mods) cut
dispatches 3.5–3.8×.

At normal capped settings, a 100-second cold boot showed the health-and-safety
screen at 59.94 FPS / 100% speed. It then restored the lab, opened and closed
the game menu, and held 59.94 FPS / 100.01% speed with a 59.9 FPS minimum
sample over wall seconds 60–98. The same sequence measured 53.23 FPS / 89.14%
before this change. Screenshots confirmed the startup screen, menu and lab.
Shutdown recorded `native=809878374`, `fallback=3366911`, `native_exc=573895`,
`hook_fb=34317298` and `smc_failed=0`. `[staticrecomp] direct calls: 187 chunk
gates` confirmed the attachment.

### Verification

- New translator test `xd_direct_calls` emits a two-chunk program with the
  patched emitter and executes it. It covers closed gates, call and resume,
  a closed caller gate, pending/unrelated exception bits, an exhausted slice
  and the loop budget. It compares full CPU state, dispatch count and total
  cycle charge with dispatcher-only execution. It also passed under
  AddressSanitizer/UndefinedBehaviorSanitizer. All 22 translator tests pass.
- `tests/direct_calls_test.cpp` covers gate attachment checks, eligibility,
  verification changes, link-register blocking, invalidation, recompute and
  detach. It also passed under both sanitizers.
- Packaging tests cover the prepared glue, headers, version-script export,
  GameCube header and pinned-source mismatch failures.
- The full `scripts/check_portable.py` suite passes locally.

### Other observations

- About 4% of the CPU/GPU thread waited in `-[CAMetalLayer nextDrawable]`,
  i.e. presentation back-pressure from the compositor/GPU. The emulation thread
  is single (`CPUThread=False`), so this wait stalls emulation and may
  contribute to perceived input delay. It was not changed here.
- Frame dumping seen in one profile was the harness's end-of-run screenshot,
  not gameplay behavior.
- Translated code itself is now the dominant cost. A `restrict` CPU-state
  experiment produced identical code; the remaining overhead is guest-register
  memory traffic and per-access bounds checks, not compiler aliasing.

### Remaining work

These measurements cover one scene: field movement, battles, cutscenes and a
longer playthrough are unverified. A player module must be rebuilt (new
translator, module glue and runtime) to receive the change. The installed app
and player profile were not modified. No commit, push, hosted CI run or
release is implied.
