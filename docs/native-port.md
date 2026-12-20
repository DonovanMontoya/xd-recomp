# Native source port (experimental)

The xd-decomp project reached 100% matched code (99.19% data) for retail USA
GXXE01 at commit `308839a8`. This branch starts a port that compiles that C/C++
source for the host CPU, instead of translating `main.dol` and running it with
ModernGekko's Dolphin-derived hardware and fallback CPU.

The existing recompilation remains the playable alpha and the Galeforce
launcher's game path. The port does not yet link, boot, or render. Nothing here
claims gameplay, performance, or parity.

## Current measured state

`scripts/port_census.py` syntax-checks every unit configured by the decomp with
the host compiler, using that unit's own include paths and defines. Baseline
(2026-12-19): WSL Ubuntu, g++/gcc 13.3, `-std=gnu++17` / `gnu11`, decomp
`308839a8`, patch `0001-host-integer-widths.patch`.

| | Units parsing on a 64-bit host |
|---|---:|
| Game code | 251 / 520 |
| SDK, MusyX, MSL and runtime libraries | 123 / 213 |
| **Total** | **374 / 733** |

Before patch 0001, the total was 141 / 733. Parsing does not mean a unit is
correct; it is not linked or run. The remaining game-code errors are dominated by
two causes, which are the substance of this port:

- **1,225 layout assertions** fail (423 distinct): decomp headers assert MWCC
  struct sizes and offsets, and any struct holding a pointer grows on a 64-bit
  host. Examples are `GStexture` (0x80), the GS model/material/matrix-stack
  objects and `PeopleWork`.
- **624 pointer-to-integer casts** lose precision. Several game interfaces pass
  pointers through `u32`. For example, `pokemonGetStatus` returns the species
  name and trainer-name pointers as `u32` status values.

The static hazard scan also counts code that compiles but cannot work as written:
fixed console RAM addresses, hardware registers and the GX write-gather pipe,
pointers rebuilt from integers, MWCC `asm` bodies, and physical/cached address
conversions. The current counts are in `build/port/census/report.md`.

## The data-model problem

The game was compiled for a 32-bit, big-endian CPU. On a 64-bit little-endian
host, four things differ:

1. **Integer widths.** The decomp defines `s32`/`u32` as `long`, which is 64 bits
   on Linux and macOS. Patch 0001 makes the host widths fixed under `TARGET_PC`.
   Done.
2. **Pointer width.** Disc files embed 32-bit pointers that are relocated in
   place. The HSD archive loader (`maximum/GSAPI/baselib/archive.cpp`) adds the
   load base to `unsigned int` fields inside the loaded buffer. Models,
   animations, scripts, message tables and battle data all go through this path
   or a similar one.
3. **Byte order.** Disc data and memory-card saves are big-endian and are read
   by casting buffers to structs.
4. **Bitfield order.** MWCC allocates bitfields from the most significant bit.
   GCC/Clang on little-endian hosts allocate from the least significant bit.
   Save records such as `DarkPokemon` use bitfields over stored bytes.

### Proposed approach: annotated disc formats over a guest arena

- **Guest arena.** One contiguous host allocation holds the game's arenas and
  heaps (`OSGetArenaLo/Hi`, the HSD/GS heaps and DVD read buffers). A 32-bit
  *guest offset* identifies a byte in it, so 32-bit relocation arithmetic keeps
  working.
- **Disc-format structs** (descriptors, file headers, records read from disc or
  card) keep their exact retail layout. Under `TARGET_PC` their fields use
  `be<T>` (a big-endian value that swaps on access) and `ptr32<T>` (a big-endian
  32-bit guest offset that resolves against the arena). On MWCC the same
  spellings are plain typedefs, so the matching build is unchanged. The existing
  size/offset assertions then stay valid on the host. They become the test that
  an annotation is complete.
- **Runtime-only structs** (live GS objects, HSD runtime objects, managers)
  become native host structs. Their MWCC size assertions are disabled under
  `TARGET_PC`, one struct at a time, after confirming nothing reads or writes
  them as raw disc or save bytes.
- **Pointer-through-integer interfaces** widen to `uintptr_t` under
  `TARGET_PC`, or switch to typed accessors when a value is also stored in game
  data.
- **Save data** stays byte-compatible with GameCube saves. Bitfields over stored
  bytes become explicit shift/mask accessors under `TARGET_PC`.

The alternative is per-format conversion at load time, as Metaforce does. It
needs a complete schema for every format before anything loads. Annotation fails
one field at a time, visibly, and keeps the retail layout as the reference. This
choice should be revisited if swap-on-access overhead measures as significant in
hot paths. Those paths can convert once into native copies.

## Platform layer

The decomp includes the Dolphin SDK, which drives console hardware. The port
compiles the game against a host implementation of the SDK interfaces in
`port/`. It does not run the SDK's hardware code.

| SDK area | Host plan |
|---|---|
| OS arena, heaps, alloc | Guest arena (above) |
| OS threads, alarms, interrupts | Host threads with a single run baton (OSThread is effectively cooperative); alarms serviced from the frame loop |
| GSthread (MWCC asm context switch) | Host fibers/coroutines |
| DVD | Reads from the verified extracted disc under `extracted/GXXE01/files` |
| CARD | Host save files, byte-compatible with GameCube card data; reuse `saves.hpp` slot and backup rules |
| PAD/SI | SDL gamepad; reuse the launcher's input configuration |
| VI | Host window, presentation and VI-rate timing |
| GX | GX-API renderer on a modern backend. Evaluate Aurora (the GX-on-WebGPU layer used by Metaforce) for API coverage, display-list and endianness handling, license, and Metal/D3D/Vulkan support before adopting it |
| AX/DSP, AI, AR | Software AX mixer feeding host audio; MusyX built with its existing `MUSY_TARGET_PC` |
| MTX | The SDK's C implementations instead of paired-single assembly |
| THP movies | Host decode path for the THP video/audio streams |
| MetroTRK, OdemuExi, DB, AMC, EXIBios, GBA link | Not built, or stubbed |

Wherever a host component replaces a Dolphin-derived one (AX mixing, GX
semantics), the replacement must keep this repository's `GPL-3.0-only` terms
compatible and preserve upstream notices.

## Where port edits live

Port edits to decomp sources are an ordered patch series in
`port/patches/xd-decomp/`, applied by `scripts/port_tree.py` to a disposable
copy at `build/port/decomp`. The pinned `lib/xd-decomp` submodule is never
modified. Every host change is guarded by `TARGET_PC`, which MWCC never defines.

This is transitional. The port will need thousands of guarded edits, and a long
patch stack is hard to maintain. The intended next step is an upstream
`TARGET_PC` policy in xd-decomp, with the retail SHA-1 build as a required gate.
That is an owner decision. Patch 0001 has not yet been built with MWCC. Its
changes are confined to `TARGET_PC` branches, but the gate should still be run.

## Milestones

Each milestone reports measurements, not just successful compilation.

1. **Baseline (this change).** Submodule pinned, patched tree, census: 374 / 733
   units parse.
2. **Parse everything needed.** Classify the 423 failing layout assertions as
   disc-format or runtime. Add `port/include/port/guest.hpp` (`be<T>`,
   `ptr32<T>`, the arena). Remove unbuilt SDK/debugger units from the port unit
   list. Target: every game unit and every retained SDK unit parses.
3. **Link and boot headless.** Host SDK stubs plus the DVD-on-files and arena
   implementations; enter `main` and reach the game's first frame loop with
   logging. Report how far boot progresses.
4. **Archive differential test.** Load real HSD archives through annotated
   structs and compare decoded descriptors with guest RAM from the existing
   recompilation at the same load point. The working recomp is the oracle.
5. **First frame.** GX backend; reach the title screen. Report frame timing.
6. **Audio, input, saves.** Report AX voice/underrun counts and verify save
   compatibility with existing card data.
7. **Gameplay parity and enhancements.** Replay the historical lab route and the
   acceptance scenarios in `docs/player-features.md`. Re-express widescreen,
   60 FPS, battle speed, text speed and the Companion as source changes; the
   interpreter-range and register-ABI hook rules then no longer apply to the
   port. Integrate the native build into Galeforce's player-side build.

## Commands

```sh
git submodule update --init --checkout lib/xd-decomp
git -C lib/xd-decomp submodule update --init extern/musyx
python3 scripts/port_tree.py      # build/port/decomp with patches applied
python3 scripts/port_census.py    # build/port/census/report.{md,json}
```

The census verifies the retail `main.dol` SHA-1 and generates the decomp's
private data headers under `build/port/census/include`. It needs GCC or Clang;
set `CC`/`CXX` to choose. To add a patch, edit `build/port/decomp` and run
`python3 scripts/port_tree.py --refresh-patch NNNN-description.patch`.
`lib/xd-decomp` is marked `update = none`, so the player setup's recursive
submodule initialization does not download it.
