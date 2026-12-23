# Native source port

The xd-decomp project is complete for retail USA GXXE01. The port pins commit
`b3e00f5`. A local rebuild on 2026-12-19 (WSL, the decomp's own pinned MWCC
toolchain) reported 737 / 737 units linked, 100.00% code and 100.00% data
matched. Both `main.dol` and the all-source `source.dol` reproduced retail SHA-1
`ff9e752e…` byte for byte. The port compiles that C/C++
source for the host CPU, instead of translating `main.dol` and running it with
ModernGekko's Dolphin-derived hardware and fallback CPU.

The port is the main version of this project since 2026-12-21, and the launcher's
default engine when a build is found. [Setup](getting-started.md) builds all of it from
a disc image. The older recompilation stays available, with its cheats and Companion. Since 2026-12-20, the port links into one native
executable (`xd-native`) on Linux x86-64 and Windows x86-64, boots, renders
through Aurora, and plays the opening through the first battle to the lab in
measured runs (below). A save in the lab and a reload into it from a new process
were measured on Windows. In deterministic mode, Linux and Windows produce
byte-identical MEM1 through the lab. Since 2026-12-21 it also builds and plays to the lab
on Apple Silicon (Mac section below). On 2026-12-22 a scripted
Linux playthrough reached the credits and the post-game (play7 below). Parity with the
recomp and full playthroughs on Windows and Mac have not been measured. Nothing here claims more than the runs
recorded.

## Architecture: the guest model

The port compiles the decomp's unmodified sources with Clang for
`powerpc-unknown-eabi`, the same 32-bit big-endian data model MWCC used, and
lowers the resulting LLVM IR to host code with `port/tools/xdlower`:

- Guest memory is a 4 GiB window reserved by the runtime. Guest address `A` is
  at host address `base + (A - 0x80000000)`, wrapping in 32 bits. Only the
  arena is committed, so a wild guest pointer faults inside the window instead
  of touching host memory.
- Pointers are 32-bit guest addresses. Loads and stores byte-swap multi-byte
  values, and `getelementptr` becomes 32-bit arithmetic with PowerPC struct
  offsets. Retail layouts, MSB-first bitfields and pointers carried in `u32`
  therefore behave exactly as on the console.
- Globals live in guest memory. Each module allocates its data in a first init
  phase, then writes initial contents and relocations in a second, then guest
  static constructors run.
- Function values are tokens; indirect calls resolve them through the runtime.
  Address-taken locals use a per-thread guest stack. Variadic calls pass a
  PowerPC-layout argument area, and `va_start` builds a PowerPC `va_list` over
  it, so Clang's own PowerPC `va_arg` code works unchanged.
- Every guest symbol gets the prefix `xdg_`. Host code implements guest
  functions it replaces (SDK, hardware, selected C library routines) under that
  name, taking and returning guest addresses.

The output is native x86-64 or arm64 code from the original source. No
PowerPC instructions are decoded or emulated, and LLVM optimizes the lowered
code like any other. Each guest memory access costs an add and, for multi-byte
values, a byte swap. That overhead has not been measured yet.

### Why not host-layout structs

The first approach on this branch compiled the decomp for the 64-bit host and
annotated disc and save formats with `be<T>`/`ptr32<T>` (patches 0001–0002,
guarded by `TARGET_PC`). It worked for HSD archives but does not scale to this
codebase:

- Game code reads disc data through many ad-hoc views as well as the canonical
  structs. For example, `effects/filter.cpp` walks the `scene_data` model table
  as a raw `void**`, and `HSD_Joint` is defined separately in `jobj.cpp`,
  `GSmodel/animation.cpp` and `GSpart.hpp`. Each view would need its own
  correct annotation, with no compiler check that one was missed.
- 624 pointer-to-integer casts, 1,237 failing layout assertions and static
  tables with embedded addresses all depend on 32-bit pointers.

The guest model removes all of these at once. The two measurements below were
taken on the same 733 units on 2026-12-20:

| | Host model (64-bit, patches 0001–0002) | Guest model (PowerPC IR, no patches) |
|---|---:|---:|
| Units that parse | 374 | 607 |
| Layout-assertion errors | 1,237 | 0 |
| Pointer-width errors | 624 | 0 |
| Units lowered to host object code | — | 630 |

The host-model parse count is from `port_census.py` with GCC. The guest-model
parse count is from `port_census.py --target powerpc-unknown-eabi` with Clang 18
and the warning downgrades from `scripts/port_guest.py`. The object-code count is
from `port_guest.py census`, which also passes `-fno-threadsafe-statics`,
`-fno-builtin` and the per-unit MWCC char signedness, so it is higher than the
syntax-only count. Patches 0001–0002 remain in the series for now. They are
guarded by `TARGET_PC`, which the guest model does not define, and they do not
affect it.

## Current measured state

### Measured runs (2026-12-20)

All runs used the verified retail disc extracted to `extracted/GXXE01`, a copy of
a fresh native memory card, and a fixed input script
(`XD_INPUT="320:A,1500:START,1800:A,…,3150:UP,3250:A"`, then A every 120
retraces from 3500). They covered the warning screen, title, new game, name
entry, the opening cinematic, the opening battle and the lab.

| Run | Platform, renderer | Retraces | Result |
|---|---|---:|---|
| run72 | Linux (WSL), headless, software adapter | 16,000 in 267 s | The opening battle completes (the opponent's Metagross faints), then the lab cutscene and dialogue, then free control in the lab. This is the same point the historical recomp run reached. Audio output has non-zero level throughout |
| win1 | Windows 11, headless, D3D12 | 2,400 | Warning screen, title, PRESS START, "no save file" card prompt |
| win2 | Windows 11, windowed, D3D12 | 900 | 300 retraces every 5.0 s (59.94 Hz real time), exit 0 |
| win3a / win3b | Windows 11, headless, D3D12, throttled | 9,000 each in 145.2 s | Baseline 150 presented frames per 300 retraces in the cinematic and battle. With `--fps60`, 270–300 per 300. The frame lock is cleared at retrace 4,730 |
| run73a / run73b | Linux (WSL), headless, `--virtual-clock` | 9,000 each | Same scenes at the same retraces with and without `--fps60`. Audio dumps are the same length (18,441,644 bytes) |
| run76 | Linux (WSL), headless, software adapter, 1280x720, all play options (`--fps60 --widescreen --text-speed fast --battle-speed 2 --unthrottled`) | 16,500 in 236.9 s | Lab reached by about retrace 12,000. Text hook scaled 100,791 calls; the battle-wait hook ran 9 waits, cutting 519 frames to 260. Widescreen captures for the title, name entry, battle HUD (4:3, centred) and lab look correct |
| win6 / win7 | Windows 11, headless, D3D12, all options | 10,500–11,100 | Access violation in `GStextureGetFormat` under the fade callback. The decomp calls that callback through a prototype that does not match its definition. The Microsoft x64 ABI assigns argument registers by position, so the arguments arrived in the wrong registers. The fix is the System V convention for guest code on Windows (see Windows notes) |
| win8 | Windows 11, headless, D3D12, 1280x720, all options, throttled | 16,500, exit 0 | Same scenes as run76, no fault. Menus run 300 per 300 retraces with 84–93% idle. The cinematic dips to 217–237 per 300, and the lab drops to about 150 per 300 (30 FPS) with 0% idle |
| run77 | Linux (WSL), headless, software adapter, 1280x720, all options, after the bridge/GP speed fixes | 16,500 in 245 s, exit 0 | Same scenes as run76 with 6 REL links. Widescreen captures of the menu, name entry, battle and lab are correct. The archive probes are unchanged (1,390 archives, 3,167,628 of 3,167,628 relocations, 1,406 of 1,406 symbols) |
| run78 | Linux (WSL), headless, all options, with the new fiber switch (`fiber_switch.cpp`) | 16,500 in 195 s, exit 0 | Lab reached, with 6 REL links and the same scenes as run77. It ran 20% faster than run77's 245 s, because fibers no longer use `swapcontext` |
| deta / detb | Linux (WSL), headless, `--deterministic`, with guest patch 0010 | 13,200 each, exit 0 | Both runs reach the lab, and all 21 captures (every 600 retraces) are byte-identical between the two runs. The hook counters are identical too |
| win9–win12 | Windows 11, headless, D3D12 on WARP (software; the GPU was in a driver error state), 1280x720, all options | 15,000–16,500 | Profiling. In the lab the game thread spent 80% of its time in the bridge: about 5,200 draws and 42,000 GP commands per frame. The causes were `getenv` on per-draw and per-clear paths, a byte-by-byte copy of each command in the host GP reader, and rebuilding the vertex layout on every draw. With those fixed (win11), the lab runs 300 per 300 retraces with 35% idle, up from 140–145 with 0% idle. The cinematic still dips to 164–254 per 300 because the game thread waits on Aurora's staging buffers, At 640x480 (win13) the same window runs 283–300 per 300 with 50–59% idle, so WARP's fill rate, not the port's CPU path, is the limit there. No hardware-GPU Windows run has been measured since |
| parl1 / parl2 / parw1 | Linux (WSL) twice and Windows 11 (WARP), headless, `--deterministic`, same input script, guest patches through 0011 | MEM1 dumped (`XD_DUMP_AT`) at retraces 3,000, 6,000 and 12,000 | All MEM1 dumps are byte-identical across the three runs, so the Linux and Windows builds compute the same game state through the lab. Before the fix, one word at retrace 3,000 differed. `gs_main` passed the return value of a void GSthread entry to `threadExitFunc`, which stored it in `thread->result`. That value was the low half of a host pointer. Host code now passes 0; `GSthreadClose`, the only reader, has no caller that uses the result. A gdb hardware watchpoint on the guest address found the writer |
| elevator, busy3 | Linux (WSL), headless; an injected long frame, then three runs to the lab with 20 busy loops saturating the host | 14,800; 13,200 each, exit 0 | The rare walk out of the lab at the elevator is XD's own collision code. The player is pinned at the left door frame. A single game frame of 5–10 vsyncs makes the 3.82-unit step's last wall test land 0.3 units behind the frame's face, near a corner. The push-out then points into the gap, and the next frames find no wall. Injecting one 5-vsync frame (`GSgfxVideoGetLastRenderTime`) reproduces it every time. Frames of 2–4 vsyncs never escape. Under the old host clock with full load, 11 lab frames were 5+ vsyncs long (longest 17.8). With the virtual clock and busy-retrace hold now the default, no lab frame exceeded 2.5 vsyncs, the lab still presented 150 frames per 300 retraces, and the only frames over 2.5 were frames 1–2 at boot |
| winvc / linvc / parvc | Windows 11 (WARP) and Linux (WSL), headless, throttled defaults (virtual clock and busy-retrace hold), all play options | 16,500 each, exit 0 | Both reach the lab with 6 REL links and present 300 frames per 300 retraces (60 FPS mode) in every window from the battle to the lab. Windows idles 23–32% in the lab. The Windows contact sheet (title, cinematic, battle, lab) is correct. Deterministic MEM1 at retraces 3,000 and 12,000 matches the earlier hashes |
| play2, fixf3 / winf3 | Linux (WSL) and Windows 11, headless, `--deterministic`, from a lab save | Story checkpoints to retrace ~6,000 | The story continued from the lab save to Lily's "find Jovi" scene and the P★DA with Krane's e-mail; each checkpoint card reloads in place. Riding the apartment elevator to 2F then crashed on both platforms (SIGFPE / 0xC0000094, integer divide by zero in `_movieDaemon`). With the PowerPC division rule both runs reach 2F and continue to retrace 6,000 with exit 0. The self-test, probes and deterministic MEM1 hashes are unchanged. The same runs showed geometry missing for a few seconds after entering areas while pipelines compiled, and the default now waits for compilation |
| play3 | Linux (WSL), headless, `--deterministic`, story checkpoints saved in game | From the P★DA save to Gateon Port; the c8 run went to retrace 20,200 | The story ran from Adon on apartment 2F through Kaminko's manor (Jovi joins the party), the old man on lab 2F, Krane's Snag Machine scene and the kidnap, the Spy Naps battle with **Teddiursa snagged**, Lily's parts request, Aidan's memo, the world map, and the Gateon Port scene with Zook, Verich and Ardos. Each checkpoint card reloads into its scene (Gateon Port: floor 0x99, story flag 964 = 140, one Shadow Pokémon). No fault, assert or stub appeared in the logs. A suspected fast-text softlock at "MIMI: MIMI!" was the input running out of A presses: with A continuing, fast text finishes the scene (run p9a), and normal speed shows the same box without a prompt arrow |
| play4 | Linux (WSL), headless, `--deterministic`, story checkpoints saved in game | From Gateon Port to Eagun beaten in the Relic Forest (story flag 964 = 270) | The story continued through Gateon Port and Agate Village to Eagun's battle in the Relic Forest. Every run exited normally with no fault, assert or panic. Kaminko's manor (including the basement), HQ, the apartments and lab 2F all behaved correctly afterwards; the trigger for the next story step was not found in that session. Unconfirmed against Dolphin: talking to Eagun again without moving starts nothing until the hero steps away and back |
| play5 | Linux (WSL), headless, `--deterministic`, story checkpoints saved in game | From Eagun (flag 270) to Cipher Lab B1 (flag 320), saved at retrace 18,600 of the last leg (play time 1:46) | The next triggers came from the disassembled floor scripts (234). Teddiursa's heart gauge was emptied and it was purified at the Relic Stone (flags 280–300). The run then went through Mt. Battle's Area 1 booth battles and Vander's scene (310), the PDA mail, the Mystery Facility and the Hexagon Brothers (320), and the Browsix and Corla battles into lab B1. Seven checkpoint cards reload in place. Of 107 runs, none faulted, asserted or panicked. Every apparent stall came from the test input (a mail waiting for A, the talk distance, A presses restarting talks). Lovrina's battle was not reached: the two-Pokémon level-14 team is too weak |
| play6 | Linux (WSL), headless, `--deterministic`, `--battle-speed 2`, story checkpoints saved in game | From Cipher Lab B1 (flag 320) to the Phenac stadium field (flag 570) | Lovrina, Pyrite, ONBS, Rockspot, Miror B., Realgam and the Phenac Pre Gym were played through; checkpoint cards reload and continue. Of 638 logged runs, 637 exited with 0; one log has no exit code. No log shows a fault or assert. A hero freeze on Phenac's stairs was XD's own Miror B. radar alert waiting for A. The Egrog/Wazzle battle was lost three times: the two-Pokémon party is under-levelled. The Shadow Pokémon met from flag 481 on were knocked out, not snagged |
| play7 | Linux (WSL), headless, `--deterministic`, `--battle-speed 2`, mostly with the renderer off, story checkpoints saved in game | From Phenac (flag 570) through Citadark Isle, Greevil and the credits (flag 970) to the opened Orre Colosseum (flag 980) | All 36 checkpoint legs replayed from their recorded input with exit code 0, a byte-identical card and a reload. No fault, assert or hang was seen. The final battle through the credits also ran with the renderer on (101,000 retraces). Snagging, purification, the PC, shops, evolution, TMs and the scooter worked. Some battles were retried from emulator-process snapshots; the replays contain only the winning input. The Orre Colosseum battles, most of Mt. Battle and purifying Lugia were not played. The two `--widescreen --fps60` runs covered less than planned, because recorded input drifts at 60 FPS |
| play8w | Linux (WSL), headless, software renderer, `--deterministic --widescreen --window 854x480`, 60 FPS off | The 36 play7 legs (flags 570-980), each from its own card | All exit with 0. 7 of 36 cards match the 4:3 recording; in the other 29 the recorded input went off course. The plain replays match 36 of 36, and three of those 29 legs match with the renderer on in 4:3 and with `--widescreen` and no renderer. Widescreen draws objects 4:3 skips, which probably moves the game's random numbers. The captures showed two faults, both fixed: the TV picture that XD draws in the screen's top left corner stayed there and never reached the TV, and the Pokémon Storage backdrop stopped at the 4:3 edges. A rerun with the fixes gave the same exit codes and card results; 503 of 528 captures were unchanged, and those that differ are screens (TVs, monitors) and the storage backdrop |
| setup-win / setup-lin | `scripts/setup.py` from fresh clones: Windows 11 (Clang 18.1.8, also in a folder with a space and accents) and a new Ubuntu 24.04 image (Clang 18.1.3), headless, `--deterministic` | MEM1 at retraces 3,000, 6,000 and 12,000, exit 0 | Identical MEM1 on both: `32856039…`, `d49daaff…`, `b0b87653…`. Windows took 9 min 42 s from an empty clone with other builds running, including the LLVM download |
| play9 | Linux (WSL), headless, software renderer, `--deterministic --widescreen --fps60 --text-speed fast --battle-speed 2`, 854x480 | New Game to the credits: 171 legs, about 3.10 million retraces | All exit with 0 and leave a byte-identical card. One leg (7,792 retraces, S.S. Libra's crate room) needed 60 FPS off. The run found seven faults, fixed afterwards: no jumping off ledges in the crate rooms at 60 FPS, Citadark's lifts at double speed, battle-start effects ending early, three effects with 4:3 edges or saw-teeth, and menu text cut at the 4:3 edge while its panel slid in. The fixes were checked with the recorded cases, a whole battle and four of the legs, not with a second full run. Three of the four legs matched; in the fourth, a cutscene now lasts as long as at 30 FPS and the recorded save input comes too early |
| pad-win / pad-lin | Virtual Xbox 360 and PlayStation 4 pads (ViGEm on Windows 11; `uinput`, Xbox only, on Linux), in a window, software renderers, normal speed, from a lab save. Linux used `scripts/setup.py` in a new Ubuntu 24.04 (WSLg), 3 min 21 s from an empty clone | Up to 4,900 retraces each, exit 0 | On Windows every button, stick and trigger reached the bridge on both pads, as did unplugging and replugging, and rumble started and stopped. The PlayStation pad loaded the save, walked the lab and opened the field menu. On Linux the Xbox pad did the same with `--fps60 --widescreen`, and saved in game; turning Rumble Feature back on started the pad's motor (retrace 2,767) and stopped it. Both systems measured sound at their output. These are the first runs of the Linux build in a window. Some presses of the Windows runs were missed; the test script released them too early by its own estimate of the game's clock, and holds timed by the wall clock were not repeated there |
| launcher-lin | The same Ubuntu, launcher and game on an Xvfb screen, scratch profile | — | Play works from the pad and the mouse. A second press starts no second game, closing the game returns to "Ready to play again", and the card is backed up. F11 and Alt+Enter switch to fullscreen and back, and Alt+Enter does not press START |

### Windows on a real GPU (2026-12-21)

RTX 2080 (driver 32.0.16.2147, D3D12), Ryzen 3 3100, Windows 11. Title, menus, ship
cinematic, opening battle, a double battle and the lab rendered correctly at 16:9; the
opening also at 4:3. With `--fps60 --widescreen` at 1920x1080 and internal scale 3, every
scene presented 300 of 300 frames per 300 retraces once shaders were cached. Idle time was
91-95% in menus, 46-69% in the cinematic, 66-76% in battle and 22-28% in the lab. The same
held in a window, including a resize during the battle.

That run found faults the software adapter had hidden: a crash in `dxcompiler.dll` while
Windows unloaded the renderer at exit, stalls of up to 6 s on a first run with cold shader
caches, a 1920x1080 window whose title bar opened off the screen, and lens flares cut at
the 4:3 edges in widescreen. Captures taken with `XD_CAPTURE_EVERY` before this date can
show the previous capture's picture: the bridge reused one readback key.

Fixes for all of these are in the tree. The flare and window fixes were checked on the
software adapters only; the exit and cold-start fixes are unconfirmed on a real GPU. The
retest did not run: Smart App Control on that PC blocked the new, unsigned `xd-native.exe`
(CodeIntegrity events 3077 and 3033), although the previous unsigned build had run there.

### Mac (2026-12-21)

Apple M4 Max, macOS 27.2.1, Homebrew `llvm@18` (18.1.8), Metal. The link reports the
same 629 units, 185 host functions and 0 stubbed imports; the self-test and both
archive probes match. Two headless `--deterministic` runs to the lab (16,500 retraces,
6 REL links) gave identical MEM1 at 12,000 and identical captures. The reference input
script was not available, so its MEM1 hashes were not compared. A windowed run at
1280x720 with `--fps60 --widescreen` (14,400 retraces, fresh card) presented 300 of
300 frames in every window after the first (296), title through battle to the lab,
with 71-97% idle. Headless captures of the opening cinematic (16:9) and battle (16:9 and
4:3) taken before and after the overlay and shadow fix show the 4:3 box and the shadow
streaks only before it. An in-lab save reloaded from a new process. F11 and Alt+Enter were
exercised with real key events. No controller was tested.

Mac and arm64 differences the build handles:
- Clang searches the macOS SDK's libc++ for guest C++; `-nostdinc++` removes it.
- Mach-O names carry an underscore, and `llvm-cxxfilt` strips one by default.
- `xdlower` converts floats to integers on arm64 as `fctiwz` and `__cvt_fp2unsigned`
  do, because arm64 clamps where PowerPC wraps, and splits `llvm.fmuladd` because
  arm64 would fuse what the x86-64 builds round twice.

The two fixes that took the opening battle to the lab were:
- guest patch 0009, the MWCC vtable placement in `FloorModuleList`;
- the host `salInitAi` setting MusyX's `synthInfo.numSamples` to 0x20, as retail
  does. Without it no synth voice ever ended, and battle move sequences waited
  forever on sound effects.

Counters in these logs come from the port's own report every 300 retraces: VI
flushes, frame buffers set, GP commands and draws, and EFB/XFB copies. There is
no fallback CPU in the port. Every guest function that runs is lowered native
code or a host replacement, and the link reports 0 stubbed imports.

### Guest-model build census

`python3 scripts/port_guest.py census` compiles every unit configured by the
decomp for the guest, lowers it, and compiles the result for the host. Baseline
(2026-12-20, WSL, Ubuntu Clang/LLVM 18.1.3, decomp `b3e00f5`, no decomp edits):

| | Units reaching x86-64 object code |
|---|---:|
| Game: `xd_app` | 224 / 233 |
| Game: `xd_GSAPI` | 94 / 114 |
| Game: `menu` | 68 / 76 |
| Game: HSD `maximum_GSAPI` / `maximum_app` | 38 / 42, 2 / 2 |
| Game: `xd_app_pokemon`, `game_unsorted` | 15 / 15, 14 / 15 |
| MusyX | 25 / 27 |
| **All units** | **630 / 733** |

Every unit that compiles for the guest also lowers. The 103 remaining units stop
at the guest compile on MWCC dialect: `asm` function bodies, lvalue casts such
as `++((int*)p)`, a few undeclared or conflicting declarations, and jumps into
scopes. 46 of them are Dolphin SDK units (`os` alone is 22 of 23), which the
host platform layer replaces. 42 are game units. Nothing is linked or run by
the census.

### Real data through lowered code: HSD archives

`python3 scripts/port_guest.py probe` lowers the decomp's `archive.cpp` and a
small guest-side bridge, then runs every resource on the verified disc through
`HSD_ArchiveParse`. Result on 2026-12-20, identical to the host-model probe:

| | |
|---|---:|
| fsys containers / resources | 2,540 / 8,416 |
| LZSS decode failures | 0 |
| HSD archives parsed by lowered decomp code | 1,390 |
| Relocated pointers inside their archive's data | 3,167,628 / 3,167,628 |
| Public symbols resolved | 1,406 / 1,406 |

Every archive on the disc has the single root symbol `scene_data` (16 also have
`bound_box`). Archives are exactly fsys resource types 1, 2 and 12.

### Lowering self-test

`python3 scripts/port_guest.py selftest` needs no disc. It lowers
`tests/guest/lower_cases.c` and checks retail byte order and struct offsets,
MSB-first bitfields, relocated pointers in static data, function-pointer tables,
PowerPC varargs, by-value aggregate copies, recursion on the guest stack,
pointers round-tripped through `unsigned int`, and integer division.

Integer division keeps PowerPC semantics, because `divw`/`divwu` never trap but
host division does. `divwu` by zero gives 0. `divw` by zero, or 0x80000000 / -1,
gives -1 for a negative dividend and 0 otherwise; these are the values in
Dolphin's hardware-tested interpreter. Remainders are `a - (a / b) * b`, as
PowerPC code computes them. 64-bit division is MWCC's `__div2i`/`__div2u`
routine. Its result for a zero divisor is not modelled, so the runtime stops
there with a named error (`xd_guest_div64_check`). The game needs this rule:
`_movieDaemon` takes `OSGetTick() % tracks` for a silent movie with 0 tracks
when the player rides the apartment elevator to 2F. That trapped on both Linux
and Windows before the rule.

## Platform layer

The decomp includes the Dolphin SDK, which drives console hardware. Guest code
keeps calling SDK functions; the port supplies host implementations under the
`xdg_` names instead of linking the SDK's hardware code. Host implementations
receive guest addresses and read or write guest memory through
`port/include/port/guest_runtime.h`.

| SDK area | Host implementation (`port/src/host`) |
|---|---|
| OS arena, heaps, alloc | Guest window with the retail arena bounds (`boot.cpp`); OS heap code stays guest code |
| OS threads, alarms, interrupts | Cooperative OS threads on host fibers with guest stacks (Windows fibers; elsewhere a callee-saved-register switch for x86-64 and arm64 in `fiber_switch.cpp`, because macOS arm64 has no working `makecontext` and Linux `swapcontext` makes a system call per switch); alarms and deferred interrupts are pumped from the frame loop (`os.cpp`, `core.cpp`) |
| GSthread (MWCC asm context switch) | Host fibers with their own guest stacks |
| DVD | Synchronous reads from the extracted disc with deferred callbacks (`dvd.cpp`) |
| CARD | Slot A on a raw 251-block card image with the SDK's file system rules, so saves are byte-compatible with a real card (`card.cpp`). The launcher picks the slot's card and backs it up (`saves.hpp`): slot 1 is `native/MemoryCardA.USA.raw`, the others are under `native/slots`, and the last 10 changed versions of each are in `native/SaveBackups` |
| PAD/SI | Aurora/SDL3 gamepads and keyboard (X=A, Z=B, Return=Start, arrows=stick); profiles persist in the user directory |
| VI | 59.94 Hz retrace clock with pre/post-retrace and pad callbacks (`vi.cpp`) |
| GX | Guest GX library runs unchanged; the host emulates the PI write-gather pipe, CP FIFO and GP front end (`gp.cpp`) and hands decoded commands to the renderer bridge (`port/render/xdrender.cpp`), which forwards them to Aurora (WebGPU: D3D12, Vulkan, Metal) |
| AX/DSP, AI, AR | The MusyX DSP command list is executed on the host (`audio.cpp`); MusyX stays guest code. The polyphase resampler is approximated and ITD is not applied |
| REL modules | Retail RELs from the disc are linked against the port's addresses through a generated retail symbol table (`rel.cpp`) |
| THP movies | The video decode runs in the bridge (Aurora's portable decoder); THP audio stays guest code |
| MetroTRK, OdemuExi, DB, AMC, EXIBios, GBA link | Not built, or stubbed |

Hardware register addresses (`0xCC00xxxx`) fall inside the guest window but are
not committed. An access faults rather than corrupting host memory, which makes
any SDK hardware code that slips into the build easy to find.

Wherever a host component replaces a Dolphin-derived one (AX mixing, GX
semantics), the replacement must keep this repository's `GPL-3.0-only` terms
compatible and preserve upstream notices.

## Where port edits live

The guest model needs no data-model edits. Decomp source edits are only for MWCC
dialect and MWCC ABI behavior that Clang does not reproduce. They go in the
ordered guest patch series in `port/patches/xd-decomp-guest/`, applied by
`scripts/port_tree.py --series guest` to a disposable copy at
`build/port/decomp-guest`, and are guarded with `XD_GUEST_MODEL`, which MWCC
never defines:

| Patch | Purpose |
|---|---|
| 0001 | MWCC dialect Clang cannot compile: lvalue casts, declarations, scope jumps, the PowerPC `va_list`, paired-single quantized casts in C |
| 0002 | Globals at fixed guest addresses, which `xdlower` resolves |
| 0003 | Declarations that match retail symbols: `fake_tgmath.h` float overloads and missing prototypes |
| 0004 | MWCC's out-of-line copies of inline functions that other units call |
| 0005 | GX paired-single assembly replaced by C |
| 0006 | Static constructor registration |
| 0007 | The GX light FIFO push |
| 0008 | Functions that MWCC let fall off the end without a return |
| 0009 | MWCC places a polymorphic class's vtable pointer after its first members; Clang places it first. `FloorModuleList`'s hand-written layout mirror follows Clang under the guest model |
| 0010 | The same vtable placement for `GSscript::Tiga`. `FloorScriptLayout.mapping` (read by `Tiga::isMapping`) is at 0x940 under the guest model. At 0x93c it read `resultVar`, so the "is a script mapped?" check behind `floorExecScriptIntegerByName` and the people move-script unblocking depended on an unrelated field |
| 0011 | The same placement for `CMetaMenu` in the Purification Chamber hologram menu (`menuHologramLayout.hpp`). The other menu units, including `menuPocketTool.cpp`, which defines the shared `CMetaMenu` methods, see its members in an 8-byte-aligned base that Clang puts at offset 8. The hologram unit saw them at 4, so every shared field (window table, fade state, key info, timers) was off by 4 between the two sides. Under the guest model the hologram layout uses the same offsets. An audit of the Clang record and vtable layouts of all 414 C++ units found no other mismatch |

The pinned `lib/xd-decomp` submodule is never modified. The host-model series
in `port/patches/xd-decomp/` (0001–0002, `TARGET_PC`) is superseded.

`xdlower` handles GCC-style inline asm that the decomp already provides for
non-MWCC compilers when it recognizes the idiom. Today the only one is the
`frsqrte` fallback in `libc/math.h` (70 uses). Anything else fails the lowering
by name instead of producing wrong code.

**Matching gate.** Every decomp patch must keep the MWCC build byte-identical.
The guest series is guarded by `XD_GUEST_MODEL` and has not been run through
the gate yet; do that before moving any of it upstream. The host-model patches
0001–0002 were applied to a clean worktree of the pinned decomp and
built with its MWCC toolchain on 2026-12-19. `main.dol` and `source.dol` both
reproduced retail SHA-1 `ff9e752e…`. Repeat this for every new patch: create a
worktree at the pin, `git apply` the series, copy `orig/GXXE01`, then run
`python3 configure.py && ninja && ninja source_dol` and
`python3 tools/check_source_dol.py`. Moving guarded edits upstream into
xd-decomp, with this gate required, is an owner decision.

## Milestones

Each milestone reports measurements, not just successful compilation.

1. **Baseline. Done.** Submodule pinned, host-model census, archive probe.
2. **Compile everything needed. Done.** 629 guest units plus the host platform
   layer link with 0 stubbed imports and 0 signature conflicts.
3. **Link and boot headless. Done.** Boots to the title and new game.
4. **Differential test. Not started.** Guest memory compared with the recomp's
   RAM at fixed load points.
5. **First frame. Done on Linux and Windows.** Title screen and 3D scenes render
   through Aurora. Guest-memory access cost in hot paths is not measured yet.
6. **Audio, input, saves. Done for the measured path.** Audio plays and the
   keyboard and gamepads work. A save/reload round trip was verified on Windows.
   In-lab SAVE showed "Your progress has been saved!", and a new process
   CONTINUEd into the lab with the same name, play time and party. A control
   run on the unsaved card defaulted to NEW GAME. On the saved 2 MiB card the
   header, directory and block-table checksums pass. Only the directory and
   blocks inside the XD file's chain changed. Saving on a blank card (file
   creation) and later-game saves have not been tested.
7. **Gameplay parity and enhancements. In progress.** Opening battle to the lab
   is measured. Play options are below.

## Toward a playable PC, Mac and Linux release

"Playable" here means milestones 3–7 are complete on all three platforms. The
port ships through the existing Galeforce launcher, not a second app: the
launcher keeps its disc import, verification, controller setup, save slots and
backups, and gains a native-port game path. The owner made the port the default on
2026-12-21, before milestone 7.

Galeforce already bundles a pinned LLVM Clang and lld, and official LLVM
releases include the PowerPC target. The player-side build would add `xdlower`,
built from this repository against the same LLVM version. Because it is built
from the player's own decomp checkout and disc, nothing derived from the game
ships.

Play options are host-side and never change the decomp source. Options that
intercept guest functions use the hook manifest `port/hooks.txt`, applied by
`xdlower -prepare -hooks` before optimization. It has three rule types:
- `wrap F` sends every use of `F` (calls, function pointers, initializers) to the
  host's `xdg_F`, which can call the original `xdg_F$xd_orig`;
- `redirect unit::C -> F` sends only the calls to `F` inside `C` to a host function;
- `export unit::V` exposes a static variable.
A rule that matches nothing, or matches more than one unit, fails the build by
name. The link checks every hook's host definition against the lowered
signature, and every host declaration of a guest symbol against its definition. The port reads `native.ini` from the user directory
(`build/user/native` in development), then applies command-line flags, and
logs the effective values at start. The launcher
writes that file. An option the port doesn't know stops it with an error, so build
the launcher and the port from the same commit.

| Option | Flag / `native.ini` key | State |
|---|---|---|
| 60 FPS (default off) | `--fps60` / `fps60` | Implemented. Before the game's pre-retrace callback, the VI clears XD's frame-lock rate whenever the game sets it. VI clock, `OSGetTime` and audio rate are unchanged. Measured 54–60 presented FPS in the cinematic and battle on D3D12, against 30 without it. Two things count frames instead of time, so the game's own rate (30 FPS) returns while they run: battle-start effects (`fade_work`, `frame_lock`) and scripts that move something by a fixed step each frame, such as the Citadark lifts (`script_move`, `script_place`). In 40 retraces a lift now moves 24 units with and without the option; it moved 48. `ledge_frames` keeps the crate rooms' look-ahead for a ledge at its 30 FPS distance. The story was played through with the option on (play9). Preview until frame-time logs are measured |
| Widescreen (default off) | `--widescreen` / `widescreen` | Preview, in the renderer bridge. Aurora stretches the content framebuffer to the window. Per draw, the bridge widens world perspective projections, keeping the vertical field of view. It keeps XD's mirrored sprite/text perspective and screen-space orthographic 2D at 4:3 in the centre, and keeps full-surface quads (fades, copy passes, backdrops) full-screen. A batch of quads that covers the screen between them counts too, if it is untextured or samples an EFB copy (the opening cinematic's blur, which used to show as a 4:3 box). Orthographic lines and single quads that run from one screen edge to the other (the striped menu backdrop, the title's line) also keep the full width. It maps partial viewports (menu portraits, the shadow pass and its backdrop) and their scissors and EFB copies through the same centre compression, aligned to whole framebuffer pixels, and `aurora.cmake` keeps resized copies from sampling outside their rectangle; without these, pale rectangles or a dark half-plane showed on the lab floor. The game's own view test (`GSboundIsInViewFast`, for models, shadows and particles) goes through the `view_corners` hook, so objects in the widened sides are no longer dropped. In a 4,700-retrace lab walk, 942 of 11,662 tests kept a box that the 4:3 test drops. The hooks on the two screen-space texture projections (`distortion_projection`, `screen_texture_projection`) have not run in a measured scene yet. Captured at 1280×720 on the title, name entry, battle, dialogue, fade and lab, and in the lab also at 860x540 and 1007x605. Off leaves projections and horizontal placement as the game set them. Independently of this option, off-screen passes taller than Aurora's 480 logical lines (512x512 shadow textures; retail's EFB has 528 lines) are squeezed to fit and copied back at full size, which keeps the empty border that stops shadows smearing across the ground. A 2D panel attached to the left or right edge (the save and continue screens' name and time panels, the main menu bar, the pause menu, the Pokémon info screen) continues to the real edge by repeating its edge column; text on such a panel may pass the 4:3 edge with it, and other 2D is clipped to the 4:3 area. Battle-start effects and fades (`fade_daemon`, `screen_projection`) stretch over the whole screen, except the Poké Balls in them, which keep their shape. The battle health and Poké Ball windows move out to the screen edges, keeping their 4:3 margin: the `panel_sprite` hook on `winSpriteDraw` picks them by menu ID, and `panel_projection` on `spriteSetEnv` puts the shift in the projection their sprites and text are drawn with. Checked in a single and a double battle, including target selection and a Shadow Pokémon; link-battle windows are untested. Known gaps: the P★DA's casing, a 3D model, ends about 10 pixels short of the left edge at 16:9 (960x540); the battle command menu and dialogue stay in the 4:3 centre; rooms can show black where the game has no geometry, the opening cinematic's light glow overlay stops short of the left edge, and the field menu's buttons are cut at the 4:3 edge for the first few frames as they slide in |
| Fullscreen, window size | `--fullscreen`, `--window WxH` | Passed to Aurora. The window size also sets the headless capture size |
| MSAA, anisotropic filtering, internal resolution | `--msaa N`, `--anisotropy N`, `--internal-scale N` | Passed to Aurora. Effects not yet verified in captures |
| Volume | `--volume N` / `volume` (0–100, default 100) | Gain on the output stream. Measured with SDL writing audio to a file: peaks 31480, 7870 and 0 at 100, 25 and 0 |
| VSync | `--vsync on\|off` / `vsync` (default off) | The VI clock paces frames either way. Off presents through Mailbox on D3D12 and Vulkan, which does not tear. On was very slow on a software adapter with a virtual display (300 retraces in 80 s against 5 s) and has not been tried on a real one, so the launcher doesn't offer it |
| Text speed | `--text-speed normal\|fast` / `text_speed` | Hook: `_msgMainSub`'s frame time ×3, as the recomp. Measured: every message frame scaled; the lab dialogue runs ahead of the normal-speed run |
| Battle speed | `--battle-speed 1\|1.5\|2` / `battle_speed` | Hook: battle-flow waits (`_fightMainWaitFrameSub`) last ceil(frames / factor), as the recomp's waits. The recomp also scales battle animation; that part is not ported. Measured over the opening battle at ×2: 9 waits, 519 → 260 frames |
| Rumble, fullscreen toggle | — | `PADControlAllMotors` reaches Aurora's gamepad rumble; Alt+Enter or F11 toggles fullscreen in a window. `--fullscreen` was measured on Windows: the window covered the 2560x1440 screen. Switching Options → Rumble Feature from Off to On makes the game start the motor (`GSinputMotorStart`). The port logs `rumble: first start on port 1` at that point (Windows, retrace 3,352) and forwards the command to Aurora's `PADControlAllMotors`. The opening battle never starts the motor. With a virtual pad on Linux, that motor start and its stop reached the pad, and both hotkeys work there and on Mac (pad-lin and launcher-lin above). Vibration of a physical controller has not been felt. The game reads gamepads only while its window has focus |
| Reset (B+X+START) | — | Restarts the program, as a console returns to the title. In `--deterministic` runs it exits |
| Skip intro movies, texture packs, Companion, cheats | — | Not started |
| Game clock (default) and `--host-clock` | virtual clock | `OSGetTime` follows the VI retrace count, as a console's timebase follows its own progress. While the game runs without waiting, one due retrace is delivered and further ones are held until it waits (or every 4 retraces if it never does). A slow host then slows the game down instead of handing one game frame a long time step. XD steps movement and wall collision by the measured frame length. At 5 or more vsyncs per frame, its own wall test can push the player through the lab elevator door frame into the void (see the elevator row in Measured runs). `--host-clock` restores host time for comparison |
| `--unthrottled`, `--deterministic` (tests only) | — | `--unthrottled` runs the VI as fast as the host allows (16,500 retraces in 48 s headless). `--deterministic` also stops host time reaching the guest. Retraces happen only when the game waits for one, or after a fixed number of pumps. OS time advances a fixed step per read, and the calendar starts at 2006-01-01. Runs with the same input then repeat, which makes rare bugs reproducible. `--virtual-clock` is accepted for old scripts and is now the default |
| Shader compilation | wait | Draws wait for a pipeline that is still compiling. A first-time compile stalls that frame instead of drawing it with geometry missing. Aurora's on-disk pipeline cache, in the user directory, warms later runs. If `initial_pipeline_cache.db` sits next to `xd-native`, a new profile starts with that list and compiles it in the background (`scripts/port_shader_seed.py` collects one from earlier runs; it stays under `build/`). The virtual clock keeps a stall from becoming a long game frame. `--async-shaders` (`async_shaders = on`) skips those draws until their pipeline is ready (pop-in) |

Each option keeps the acceptance scenarios in `docs/player-features.md`.

**Paths in the build.** `__FILE__` strings land in guest static data. The guest compile
maps the checkout's folder to `xd-recomp` in them, so a build in any folder, on any
system, has the same guest memory layout. MEM1 hashes recorded before 2026-12-22 differ
from later ones for this reason alone.

**Calling convention on Windows.** PowerPC, System V x86-64 and AAPCS64 assign
integer and floating-point arguments to separate registers. The decomp relies on
that: it calls functions through pointer types whose parameter lists disagree
with the definitions. For example, the fade effects call
`(u32, s32, ptr, ptr, f32 ×4)` callbacks that are defined as
`(u32, bool, f32 ×4, ptr)`. The Microsoft x64 convention assigns registers by
position, which corrupts these calls; it crashed the end-of-battle fade. So on
Windows x86-64, `xdlower` gives guest functions, calls to them and indirect calls
the System V convention (`x86_64_sysvcc`), and host code uses `XD_GUEST_ABI`
(`__attribute__((sysv_abi))`, part of `XDG`).

Windows builds run natively (`port_guest.py` with Windows Python, an LLVM 18
release and the MSVC build tools, all found by `scripts/port_toolchain.py`) or
cross-compile from WSL (`port_guest.py link --host-triple x86_64-pc-windows-msvc
--msvc DIR --winsdk DIR`). Both use the MSVC STL and `link.exe`. The renderer DLL
builds with `cl` and CMake, and Aurora fetches prebuilt Dawn and SDL3. Mac builds
use Metal and Linux uses Vulkan through the chosen GX backend. Distribution keeps
the Galeforce model: the player's own disc feeds a local build, and no game data or
built binary is shipped.

## Commands

The setup page runs these for players (`scripts/setup.py`).

```sh
git submodule update --init --checkout lib/xd-decomp
git -C lib/xd-decomp submodule update --init extern/musyx

# Guest model. Needs Clang with the PowerPC target plus LLVM development
# files: setup.py's own copy in .cache is found by itself; otherwise set
# XD_CLANG and XD_LLVM (an LLVM prefix with include/ and lib/).
python3 scripts/port_guest.py selftest   # disc-free lowering checks
python3 scripts/port_guest.py census     # build/port/guest/report.{md,json}
python3 scripts/port_guest.py probe      # lowered archive parser over the disc
python3 scripts/port_guest.py link       # build/port/guest/xd-native (guest-win on Windows)
# Mac: export XD_LLVM=$(brew --prefix llvm@18) XD_CLANG=$XD_LLVM/bin/clang
# (on separate lines); scripts/package_native_mac.py wraps the launcher as an app.
# Renderer bridge: CMake project in port/render (Aurora submodule), producing
# libxdrender.so / libxdrender.dylib / xdrender.dll; copy it next to xd-native.

# Run from the repository root (disc in extracted/GXXE01).
build/port/guest/xd-native [--fps60] [--widescreen] [--window 1280x720] ...
XD_HEADLESS=1 XD_CAPTURE_EVERY=300:DIR XD_INPUT="320:A,1500:START" \
    build/port/guest/xd-native --frames 3000 --card-a COPY.raw

# Host model (superseded, kept for comparison).
python3 scripts/port_tree.py             # build/port/decomp with patches applied
python3 scripts/port_census.py           # build/port/census/report.{md,json}
python3 scripts/port_census.py --decomp lib/xd-decomp --cc clang --cxx clang++ \
    --target powerpc-unknown-eabi --out build/port/census-ppc32
python3 scripts/port_archive_probe.py    # host-layout archive parser over the disc
```

Debugging environment variables:
- Logging and tracing: `XD_LOG`, `XD_DVD_TRACE`, `XD_REL_TRACE`, `XD_GP_TRACE`.
- Backtraces and dumps: `XD_GP_BT`, `XD_GS_BT=N[:SKIP][@RETRACE]` (GSthread
  backtraces), `XD_BT_AT=R,...`, `XD_DUMP_AT=R:PATH` (MEM1, plus host holder
  data on Linux), `XD_FAULT_DUMP=PATH`.
- Checks: `XD_HEAP_CHECK=ADDR:N`, `XD_STATIC_GUARD`, `XD_WATCHDOG`, `XD_STRICT_STUBS`.
- Capture and input: `XD_AUDIO_DUMP=WAV`, `XD_CAPTURE=R:PATH`,
  `XD_CAPTURE_EVERY=K:DIR`, `XD_INPUT=R:BUTTON,...`.
- Renderer: `XD_HEADLESS=1`, `XD_RENDER=0|PATH`, `XD_AUDIO=0`, `XD_CACHE_DIR=PATH`
  (shader caches there instead of in the user directory).
- Profiling: `XD_PROFILE=1` adds a per-report line splitting wall time into GP
  processing (and the bridge within it), retrace/poll, the AI callback (DSP mix,
  audio output) and guest code. On Windows, `XD_SAMPLE=PATH` (with
  `XD_SAMPLE_FROM=R`) samples the game thread's stack about once per millisecond;
  `python3 scripts/port_profile.py PATH --symbolizer llvm-symbolizer` reports self
  and inclusive time by function, using the PDBs next to the exe and bridge DLL
  (copy `xdrender.pdb` there). Use perf on Linux.

The census, probe and guest builds verify the retail `main.dol` SHA-1 and
generate the decomp's private data headers under `build/port`. To add a patch,
edit `build/port/decomp` and run
`python3 scripts/port_tree.py --refresh-patch NNNN-description.patch`.
`lib/xd-decomp` is marked `update = none`, so the player setup's recursive
submodule initialization does not download it.
