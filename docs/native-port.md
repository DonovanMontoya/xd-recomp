# Native source port (experimental)

The xd-decomp project is complete for retail USA GXXE01. The port pins commit
`b3e00f5`. A local rebuild on 2026-12-19 (WSL, the decomp's own pinned MWCC
toolchain) reported 737 / 737 units linked, 100.00% code and 100.00% data
matched. Both `main.dol` and the all-source `source.dol` reproduced retail SHA-1
`ff9e752e…` byte for byte. This branch starts a port that compiles that C/C++
source for the host CPU, instead of translating `main.dol` and running it with
ModernGekko's Dolphin-derived hardware and fallback CPU.

The existing recompilation remains the playable alpha and the Galeforce
launcher's game path. The port does not yet link, boot, or render. Nothing here
claims gameplay, performance, or parity.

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
PowerPC varargs, by-value aggregate copies, recursion on the guest stack, and
pointers round-tripped through `unsigned int`.

## Platform layer

The decomp includes the Dolphin SDK, which drives console hardware. Guest code
keeps calling SDK functions; the port supplies host implementations under the
`xdg_` names instead of linking the SDK's hardware code. Host implementations
receive guest addresses and read or write guest memory through
`port/include/port/guest_runtime.h`.

| SDK area | Host plan |
|---|---|
| OS arena, heaps, alloc | Guest window and arena (the runtime above); OS heap code can stay guest code |
| OS threads, alarms, interrupts | Host threads with a single run baton (OSThread is effectively cooperative); alarms serviced from the frame loop; one guest stack per thread |
| GSthread (MWCC asm context switch) | Host fibers/coroutines with their own guest stacks |
| DVD | Reads from the verified extracted disc under `extracted/GXXE01/files` |
| CARD | Host save files, byte-compatible with GameCube card data; reuse `saves.hpp` slot and backup rules |
| PAD/SI | SDL gamepad; reuse the launcher's input configuration |
| VI | Host window, presentation and VI-rate timing |
| GX | GX-API renderer reading guest-memory (big-endian) display lists, textures and vertex arrays. Evaluate Aurora (the GX layer used by Metaforce) for API coverage, display-list handling, license and Metal/D3D/Vulkan support |
| AX/DSP, AI, AR | Software AX mixer feeding host audio; MusyX stays guest code |
| MTX | The SDK's C implementations instead of paired-single assembly |
| THP movies | Host decode path for the THP video/audio streams |
| C library hot spots | `memcpy`/`memset`/`strcmp` and similar can be host functions over guest memory |
| MetroTRK, OdemuExi, DB, AMC, EXIBios, GBA link | Not built, or stubbed |

Hardware register addresses (`0xCC00xxxx`) fall inside the guest window but are
not committed. An access faults rather than corrupting host memory, which makes
any SDK hardware code that slips into the build easy to find.

Wherever a host component replaces a Dolphin-derived one (AX mixing, GX
semantics), the replacement must keep this repository's `GPL-3.0-only` terms
compatible and preserve upstream notices.

## Where port edits live

The guest model needs no data-model edits. Decomp source edits are only for MWCC
dialect Clang cannot compile (`asm` bodies, lvalue casts, a few declarations).
They go in the ordered patch series in `port/patches/xd-decomp/`, applied by
`scripts/port_tree.py` to a disposable copy at `build/port/decomp`. Guard them
with `XD_GUEST_MODEL`, which MWCC never defines. The pinned `lib/xd-decomp`
submodule is never modified, and the guest census and probe currently run on it
unpatched.

`xdlower` handles GCC-style inline asm that the decomp already provides for
non-MWCC compilers when it recognizes the idiom. Today the only one is the
`frsqrte` fallback in `libc/math.h` (70 uses). Anything else fails the lowering
by name instead of producing wrong code.

**Matching gate.** Every decomp patch must keep the MWCC build byte-identical.
Patches 0001–0002 were applied to a clean worktree of the pinned decomp and
built with its MWCC toolchain on 2026-12-19. `main.dol` and `source.dol` both
reproduced retail SHA-1 `ff9e752e…`. Repeat this for every new patch: create a
worktree at the pin, `git apply` the series, copy `orig/GXXE01`, then run
`python3 configure.py && ninja && ninja source_dol` and
`python3 tools/check_source_dol.py`. Moving guarded edits upstream into
xd-decomp, with this gate required, is an owner decision.

## Milestones

Each milestone reports measurements, not just successful compilation.

1. **Baseline. Done.** Submodule pinned, host-model census, archive probe.
2. **Compile everything needed. In progress.** Guest model working end to end
   on real data; 630 / 733 units reach host object code. Remaining: the 42 game
   units on MWCC dialect, the 6 runtime and 7 MSL units, and the decision on
   which SDK units are replaced rather than compiled.
3. **Link and boot headless.** Host SDK layer (OS, DVD-on-files, arena, threads
   with guest stacks), a guest-wide symbol check that every `xdg_` reference
   resolves, then enter `main` and reach the game's first frame loop with
   logging. Report how far boot progresses.
4. **Differential test.** Compare guest memory at fixed load points (archives
   loaded, first field scene) with RAM from the existing recompilation, which
   serves as the oracle.
5. **First frame.** GX backend; reach the title screen. Report frame timing and
   the cost of guest memory access in hot paths.
6. **Audio, input, saves.** Report AX voice/underrun counts and verify save
   compatibility with existing card data.
7. **Gameplay parity and enhancements.** Replay the historical lab route and the
   acceptance scenarios in `docs/player-features.md`. Re-express widescreen,
   60 FPS, battle speed, text speed and the Companion as source changes; the
   interpreter-range and register-ABI hook rules then no longer apply to the
   port. Integrate the native build into Galeforce's player-side build.

## Toward a playable PC, Mac and Linux release

"Playable" here means milestones 3–7 are complete on all three platforms. The
port ships through the existing Galeforce launcher, not a second app: the
launcher keeps its disc import, verification, controller setup, save slots and
backups, and gains a native-port game path. Until milestone 7, the recompiled
build stays the launcher's default.

Galeforce already bundles a pinned LLVM Clang and lld, and official LLVM
releases include the PowerPC target. The player-side build would add `xdlower`,
built from this repository against the same LLVM version. Because it is built
from the player's own decomp checkout and disc, nothing derived from the game
ships.

Play options in the native port are ordinary source changes instead of runtime
hooks, so they can be broader than the recomp's:

| Option | Native-port implementation |
|---|---|
| Widescreen (default off) | World aspect via the game camera's perspective; the HUD stays 4:3 and edge-anchored through XD's mirrored sprite projection. Framebuffer-copy and shadow orthographic passes keep their original projection |
| 60 FPS (default off) | XD's native 60 Hz presentation (lock rate 0), elapsed-time accounting unchanged; frame-time logging before it is advertised |
| Internal resolution, MSAA, anisotropic filtering | GX backend render-target scale; EFB copies and readbacks scaled consistently |
| Battle speed, text speed / instant text | Battle wait helpers, waza timeline and `_msgMainSub` mode, following `docs/decomp-integration.md`; command order, RNG and prompts unchanged |
| Skip intro movies, faster boot | Title flow and THP playback |
| Texture packs | Keep the Dolphin pack format the recomp supports; the loader is reimplemented in the GX backend, since the recomp's loader lives in Dolphin VideoCommon |
| Companion and gameplay options | Existing `Live/` protocol and gameplay options, read directly from guest memory |

Each option keeps the acceptance scenarios in `docs/player-features.md`.
Windows builds use Clang. Mac builds use Metal and Linux uses Vulkan through the
chosen GX backend. Distribution keeps the Galeforce model: the player's own disc
feeds a local build, and no game data or built binary is shipped.

## Commands

```sh
git submodule update --init --checkout lib/xd-decomp
git -C lib/xd-decomp submodule update --init extern/musyx

# Guest model. Needs Clang with the PowerPC target plus LLVM development
# files; set XD_CLANG and XD_LLVM (an LLVM prefix with include/ and lib/).
python3 scripts/port_guest.py selftest   # disc-free lowering checks
python3 scripts/port_guest.py census     # build/port/guest/report.{md,json}
python3 scripts/port_guest.py probe      # lowered archive parser over the disc

# Host model (superseded, kept for comparison).
python3 scripts/port_tree.py             # build/port/decomp with patches applied
python3 scripts/port_census.py           # build/port/census/report.{md,json}
python3 scripts/port_census.py --decomp lib/xd-decomp --cc clang --cxx clang++ \
    --target powerpc-unknown-eabi --out build/port/census-ppc32
python3 scripts/port_archive_probe.py    # host-layout archive parser over the disc
```

The census, probe and guest builds verify the retail `main.dol` SHA-1 and
generate the decomp's private data headers under `build/port`. To add a patch,
edit `build/port/decomp` and run
`python3 scripts/port_tree.py --refresh-patch NNNN-description.patch`.
`lib/xd-decomp` is marked `update = none`, so the player setup's recursive
submodule initialization does not download it.
