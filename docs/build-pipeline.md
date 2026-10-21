# Build and module pipeline

`./xd` is a small shell wrapper around [`scripts/xd.py`](../scripts/xd.py).
It gives the XD build fixed input/output locations and verifies the executable
before game-specific work. It does not replace the dependency build systems.
DolRecomp, the module template, and ModernGekko each have their own CMake build.

For guided first-time setup, use `./xd setup` and the
[setup assistant guide](getting-started.md). The assistant invokes this existing
pipeline; it does not introduce another translation or game-module format.

## Inputs and outputs

| Path | Contents | Rebuild or preserve? |
| --- | --- | --- |
| `iso/` | Local disc input | Preserve privately |
| `extracted/GXXE01/` | Disc filesystem, including `sys/main.dol` | Re-extract from the disc if needed |
| `generated/GXXE01/generated/` | Translated C, metadata, copied DOL, cache stamp | Regenerable, private |
| `lib/DolRecomp/build/` | Translator build | Regenerable |
| `build/module/` | Compiled game module | Regenerable, private |
| `lib/ModernGekko/build/` | Runtime, tools, XD mod and launcher | Regenerable |
| `build/user/` | Development configuration and saves | Preserve; not disposable build cache |
| `build/mac/` | Locally packaged Mac app | Regenerable, contains private game data |

The ignored status of `build/` does not make all its contents safe to delete.
In particular, a clean-build experiment must not remove `build/user`.

## Extraction and identity

`extract` uses a separately supplied `dtk` executable. When no extraction exists,
it extracts to `extracted/GXXE01.partial`, verifies that result, then renames it
into place. If an extraction already exists, it verifies it instead of replacing
it. The checks require the exact DOL SHA-1
`ff9e752ead9914af0b363ae6c831a34ccce189d2`, a `boot.bin` beginning with `GXXE01`,
and a `files/` directory.

These checks reject unsupported executables. They are not an exhaustive hash
manifest for every asset in the extracted filesystem. If data was edited while
the DOL stayed original, the DOL check alone would not detect that.

## Translation and its cache

`translator` builds the pinned DolRecomp with testing enabled. `translate`
verifies the DOL and builds the translator if its executable is missing. It
computes this cache identity:

```text
SHA-256(original main.dol bytes || translator executable bytes)
```

If that identity matches `xd-input.sha256`, translation is skipped. Otherwise
the command invokes DolRecomp's GameCube path and copies the original DOL into
the generated directory. Translator source changes only affect this cache after
the translator binary is rebuilt. The stamp is not a substitute for validating
that all generated files still exist and are intact.

DolRecomp produces C and dispatch metadata, not recovered source with the
original class names and types. The host compiler optimizes that translation.
Keep those generated files private even though their output language is C.

## Building the module

`module` first runs the translation step, then configures RecompCore's
`module-template`. The XD wrapper supplies `GAME_ID=GXXE01`, `GENERATED_DIR`, the
GXRuntime location, and `RECOMPCORE_MODULE_OPT_LEVEL`. The wrapper defaults to
optimization level 1; `--opt` must precede the subcommand.

The current XD wrapper chooses `.dylib` on macOS and `.so` elsewhere. That is one
of the reasons this wrapper is not yet a complete native Windows build path,
even though upstream ABI headers include Windows support.

The template's `module_export.c` wraps the generated dispatcher. Its descriptor
includes ABI version, CPU ABI version, CPU state size, game identity, entry point,
dispatch function, code/SMC ranges, and chunk validation metadata. The export used
by the direct probe is `staticrecomp_get_module`. Do not treat an arbitrary shared
library with the right filename as a compatible module.

`CPUState` layout is a binary contract. A host compiler accepting both libraries
does not prove that they agree on its fields. The ABI and size checks catch
important forms of drift; keeping the dependencies pinned remains necessary.

## Building the runtime and XD frontend

`runtime` configures ModernGekko with the project hook
`CMAKE_PROJECT_ModernGekko_INCLUDE=frontend/target.cmake`. The deferred CMake hook
adds the XD launcher and mod, installs the Karla font/resources, and includes
the renderer and loader modifications.

Those modifications operate on copied source under build output.
[`hooks.cmake`](../frontend/hooks.cmake) changes the loader copy's register
restoration policy for the versioned XD mod only.
[`widescreen.cmake`](../frontend/widescreen.cmake) substitutes a modified renderer
source that calls the XD UI correction. Neither requires a dirty upstream tree.
The loader integration checks expected source fragments and fails if the pinned
source no longer matches. A dependency update therefore needs a fresh inspection
of these integrations, not just a successful submodule fetch.

On macOS the wrapper disables Vulkan/MoltenVK for this build path. On Linux an
optional local SDK supplies headers/libraries under `.cache/sdk`. These choices
do not supply every host runtime dependency or certify a backend on every GPU.

## Choosing the smallest useful rebuild

For a change to `camera.c`, `gameplay.c`, settings, or a copied frontend policy,
start with `./xd runtime`. A full game-module rebuild is normally unnecessary.
For translator changes, rebuild the translator before asking the translation
cache to decide whether output is current. For module compiler flags, rebuild
the module. For documentation, no native rebuild is needed.

```sh
./xd verify
./xd runtime                  # frontend/mod/runtime changes
./xd probe                    # requires an already built compatible game module
python3 scripts/check_portable.py
```

The direct probe in [`native_probe.c`](../tests/native_probe.c) validates the
descriptor and calls translated `abs` at `0x800DE6B4` with five inputs, including
signed edge cases. It checks result, return PC, and exception state. This is
useful evidence that a module can be loaded and execute a small routine; it says
nothing about rendering, devices, save loading, or a battle.

## Local Mac packaging

The existing-build updater verifies inputs, builds runtime/settings, checks their
version, moves the old app into a backup, and packages the replacement. On a
reported failure it restores the previous app and overlaid source files. It
does not roll back all build outputs or survive every possible forced shutdown.
The version comes from [`frontend/version.hpp`](../frontend/version.hpp).

The app includes the runtime, XD mod, generated game module, runtime Sys files,
defaults, and extracted game filesystem. That makes it a private local artifact,
not a source-release download. See [Mac installation](mac-installation.md) for
the supported updater and rollback path. The root setup entrypoints now open the
browser assistant, which obtains a hash-verified pinned extraction tool and
calls the existing local build before the Mac packaging step.
