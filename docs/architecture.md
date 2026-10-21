# Architecture and execution

The game still sees a PowerPC machine. The change is that much of its CPU work
can execute through C translated ahead of time and compiled for the host.
ModernGekko connects that code to Dolphin-derived hardware support. There is
also a fallback CPU path. This design lets the prototype boot before every
runtime path has a native replacement, but it retains many of an emulator's
responsibilities.

The original disc provides both the executable and the data the game loads.
Translating `main.dol` does not translate textures, audio banks, scripts, models,
or every possible dynamically loaded executable into a new asset format. The
runtime still has to supply the disc, memory, devices, interrupts, and rendering
behavior those instructions expect.

## The three libraries to keep separate

The generated **game module** is built from the original DOL. It exports a module
descriptor and a dispatch function. It is specific to the input executable and
host architecture. The project does not distribute it.

The **runtime** loads the game and module, owns the machine model, and switches
between translated and fallback execution. The relevant ModernGekko entry is
[`dolphin_runtime.cpp`](../lib/ModernGekko/src/runtime/dolphin_runtime.cpp).
The execution loop lives deeper in RecompCore, under
`Source/Core/Core/PowerPC/StaticRecomp/`.

The **XD mod** is `xd-camera.so` or `xd-camera.dylib`. Despite the filename,
[`camera.c`](../frontend/camera.c) now contains camera, timing, text, audio, and
accessibility enhancements and includes [`gameplay.c`](../frontend/gameplay.c).
It is handwritten integration code, not the generated game module. Rebuilding
this small library does not require retranslating or recompiling all game code.

```mermaid
flowchart TD
  Disc[Local retail disc] --> Extract[Verified extraction]
  Extract --> DOL[main.dol]
  DOL --> Translate[DolRecomp]
  Translate --> C[Generated C and metadata]
  C --> Module[Host game module]
  Extract --> Runtime[ModernGekko runtime]
  Module --> Runtime
  Mod[XD enhancement mod] --> Runtime
  Runtime --> Native[Translated CPU dispatch]
  Runtime --> Fallback[Fallback CPU execution]
  Native --> Machine[Shared guest memory and machine state]
  Fallback --> Machine
  Machine --> Devices[Dolphin-derived video, audio, input and devices]
```

## One trip through the execution loop

Read `StaticRecompCore_Run.cpp` in the pinned RecompCore tree alongside this
description. The core holds a generated-code `CPUState` and Dolphin's PowerPC
state. They represent the same guest CPU through different interfaces.

At the start of a timing slice, the core advances scheduled hardware events.
It then checks the current guest program counter. Native dispatch requires an
active matching module, coverage for that address, and a usable code chunk.
Host-call addresses are handled at their own boundary.

Before entering a native burst, `SyncIn()` copies the relevant CPU state into
the generated-code representation. The module dispatcher executes a translated
segment and writes its next guest PC back into that state. The core can dispatch
again while the next address is usable, the timing budget remains, and the CPU
is still running. `SyncOut()` returns the state to Dolphin when the burst ends.
See `StaticRecompCore_Sync.cpp` for the actual fields and conversion rules.

Generated code charges cycles through `downcount`. The loop flushes those
charges into Dolphin's timing budget and advances the guest timebase with a
remainder. Even a dispatch that reports no charge costs at least one cycle in
this loop, so an empty/default dispatch cannot prevent timing progress.
Exceptions and enabled interrupts can end a burst. Hardware event scheduling
must keep working while native code runs; host execution speed alone cannot
decide guest time.

If native dispatch is unavailable, the core takes a fallback path. A forced
fallback range executes through the interpreter one instruction at a time. Other
uncovered execution can use the fallback JIT when present. Without a fallback
JIT, an interpreter loop runs until another dispatch boundary or the timing
budget is reached. There is also a generated instruction-fallback callback for
individual operations. These paths explain why “the module compiled” does not
mean “every executed instruction was native.”

## Why the runtime checks code bytes

The module was compiled from particular original instructions. If a game patch,
code write, or runtime workaround changes those instructions in RAM, executing
the old translation would be wrong.

The module descriptor supplies chunk ranges and FNV-1a 64-bit hashes of the
original text bytes. RecompCore tracks chunks as unverified, verified, or failed.
Before first dispatch into an unverified chunk it hashes the current guest
bytes. A mismatch makes the chunk unavailable for native dispatch. Instruction
cache invalidation can mark affected chunks for verification again. The exact
policy is in `StaticRecompCore_SMC.cpp`.

This hash is a consistency check between code and translation, not a security
signature. The whole-input SHA-1 used by `./xd verify` answers a different
question: whether the extracted DOL is the supported retail executable.

This distinction caused a real integration issue. Dolphin's save-state saving
workaround rewrote game instructions, which invalidated a native chunk. The
project's [game profile](../config/GXXE01.ini) disables that workaround. Ordinary
memory-card saving remains a separate operation. Editing camera data instead of
instruction bytes also avoids introducing that kind of code mismatch.

## Memory and hardware access

Ordinary guest RAM is exposed to translated execution through `CPUState`.
Accesses requiring hardware behavior go through callbacks. In
`StaticRecompCore_Hooks.cpp`, external reads/writes are routed through Dolphin's
MMU and devices. Stores to the GX gather-pipe page at `0xCC008000` have a direct
GPFifo path. The game is still producing console graphics commands; compiling
the CPU code does not turn those commands into a handwritten host renderer.

The same applies to audio and input. Guest code talks to the supported machine
interfaces. XD's volume and controller enhancements operate within those paths.
They do not establish that every audio playback route or physical controller
has been tested.

## How the decomp helps

This build does not compile the matching decomp's C++ into the game module.
[`scripts/xd.py`](../scripts/xd.py) sends the verified DOL to DolRecomp. Matching
progress therefore does not automatically change this port's output.

Recovered source still matters. It identifies function boundaries, call-site
contracts, timing units, ownership of camera state, and layouts such as the
`0xC4` party Pokémon record. That evidence makes hooks less speculative. A
recovered function also need not be a finished host replacement: it may depend
on the original ABI, big-endian memory, allocator, scheduler, or hardware.
The [decomp analysis](decomp-integration.md) separates already available findings
from work that still needs investigation.

## Source trail

- [`module_loader.cpp`](../lib/ModernGekko/src/runtime/module_loader.cpp): dynamic
  loading and descriptor validation.
- [`StaticRecompABI.h`](../lib/ModernGekko/vendor/dolphin/Source/Core/Core/PowerPC/StaticRecomp/StaticRecompABI.h):
  module fields, dispatch contract, ranges, and hash metadata.
- [`StaticRecompCore_Run.cpp`](../lib/ModernGekko/vendor/dolphin/Source/Core/Core/PowerPC/StaticRecomp/StaticRecompCore_Run.cpp):
  timing slices, native bursts, host calls, fallback, and stepping.
- [`StaticRecompCore_SMC.cpp`](../lib/ModernGekko/vendor/dolphin/Source/Core/Core/PowerPC/StaticRecomp/StaticRecompCore_SMC.cpp):
  address lookup, code verification, invalidation, and native eligibility.
