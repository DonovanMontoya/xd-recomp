# Technical documentation

Looking to play rather than work on the code? Start with
[first-time setup](getting-started.md). The downloadable launcher and its
release process are described in [the Galeforce app](galeforce-app.md).

This guide explains the implementation in this repository and its pinned
dependencies. Start with the architecture, then follow the area you want to
change. The build instructions for players are in the [project README](../README.md).

1. [Architecture and execution](architecture.md): what gets translated, what
   remains emulated, how native and fallback execution share CPU state.
2. [Build and module pipeline](build-pipeline.md): input verification, translation
   caching, module ABI, runtime targets, and local packaging.
3. [Hooks and guest memory](hooks-and-memory.md): entry/return hooks, replacements,
   register preservation, interpreter ranges, and adding a hook safely.
4. [Rendering and time](rendering-and-timing.md): widescreen, XD's unusual UI
   projection, menu portraits, VI timing, 60 Hz presentation, and battle speed.
5. [Companion protocol and gameplay edits](companion-protocol.md): files, request
   lifecycle, record layouts, stat validation, and the limits of the editor.
6. [Settings, saves, and process lifetime](settings-and-saves.md): configuration
   ownership, launcher/child behavior, ordinary saves, backups, and snapshots.
7. [Testing and diagnosis](testing-and-diagnosis.md): what each test establishes,
   runtime counters, reproducible experiments, and how to investigate failures.
8. [Gameplay option implementation](gameplay-hooks.md): capture, EXP, purification,
   inventory, money, and collision hooks, including their call-site restrictions.

[Texture-pack setup and compatibility](texture-packs.md) explains the existing
Dolphin-format replacement loader, profile paths, and how to test a pack.

[Performance investigation](performance.md) records the measured Mac CPU
bottlenecks, targeted fixes, original/60 Hz comparisons, and remaining limits.

[Native source port](native-port.md) is the experimental branch work that compiles
the completed xd-decomp source for the host: data-model strategy, platform layer,
milestones, and the measured compile census.

For the reverse-engineering evidence behind the hooks, read
[decomp integration](decomp-integration.md). For platform installation details,
see [Mac installation](mac-installation.md). The [feature checklist](player-features.md)
tracks gameplay acceptance; the [publication audit](publication-audit.md) records
the source-distribution boundary. License terms are in [LICENSE](../LICENSE) and
[NOTICE.md](../NOTICE.md).

## Scope and source versions

These chapters describe the source after the 0.6.0 release-readiness changes.
They are source explanations, not a new gameplay validation report. Retail USA
GXXE01 is the only supported input. Addresses, record offsets, and call-site
filters are specific to that executable.

The dependency pins used for this documentation are:

| Component | Commit | Role |
| --- | --- | --- |
| ModernGekko | `edd460adad0e82b56909af1d793642c83b6d31c8` | Runtime, module/mod loading, frontend integration |
| DolRecomp | `1bec3554ecc4817cf78319ca3d8a0669477f29fa` | PowerPC translation |
| RecompCore, nested under ModernGekko | `10f7ac4fe48f74485fbc161ebf4d67242e11e671` | Dolphin-derived hardware and static-recomp CPU core |

Links into `lib/` require the relevant submodule checkout when reading locally.
On GitHub, open the pinned submodule and follow the same relative source path.
New upstream behavior should be checked against a new pin before changing these
descriptions.

## Terms used here

**Guest** means the GameCube program and its machine state. A guest pointer is a
32-bit address in that machine, not a host C pointer. **Host** means the computer
running the port. **Module** means the compiled translation of the game DOL.
**Mod** means the separate XD enhancement library. **Fallback** means CPU
execution outside the normal translated dispatch path; its paths include JIT
execution, interpreter stepping, and instruction-level callbacks.

A **chunk** is a translation/code-validation region. It is not necessarily a
decompiled function, a frame, or a single CPU instruction. Keep those units
separate when reading counters or deciding what a test proved.
