# Galeforce launcher releases

## Native-port downloads

`python3 scripts/package_launcher.py` builds the download for the computer it runs on
into `build/launcher-release`; `.github/workflows/launcher.yml` does so for Windows,
Mac and Linux on every change to `main`, and a `v*` tag makes a draft release. The
download is a project folder at one commit, with its Git link, and the native-only
launcher at the top. The launcher finds its folder, and **Open setup** starts
`scripts/setup.py` there. The script unpacks the finished archive and checks its
contents, Git state, version and first screen.

The rest of this page is mainly about the older, self-contained app (`./xd release`).

Galeforce is the downloadable launcher. A player opens it, selects their own USA disc
image, and Galeforce prepares the game on their computer. It then shows the usual
settings, controls, cheats, saves and Companion pages. Settings save as they
change, and **Play** starts the game. Players don't need Python, Git, a compiler or a source clone.

A release contains no disc data, extracted files, translated code or game
module. The game module is a translation of the retail executable, so each
player builds it from their own disc instead.

## What first launch does

The launcher's setup screen runs four steps in a background thread
([`game_setup.hpp`](../frontend/game_setup.hpp)):

1. **Check your disc.** Reads the game ID from ISO/GCM, RVZ/WIA and CISO headers
   without extracting. Other IDs are rejected with a specific message
   (European and Japanese releases are named). GCZ headers are compressed; those
   are checked after extraction. About 3 GB of free space is required.
2. **Extract game files.** Runs the bundled `dtk disc extract` into
   `Game/GXXE01.partial`, verifies `boot.bin`, the `files` directory and the
   `main.dol` SHA-1, then moves it into place. An existing extraction is
   replaced only after the new one passes verification.
3. **Translate game code.** Runs the bundled DolRecomp, then writes the module
   tables. This is a C++ port of `module-template/gen_module_tables.py`; a
   disc-free test pins its output to the Python script's.
4. **Build native code.** Compiles every translated chunk, the GXRuntime CPU
   sources and `module_export.c` with the bundled clang, using all CPU cores,
   then links with the bundled lld. Flags match the module template: `-O2`,
   ThinLTO, `-ffp-contract=off`, `-fno-fast-math`, hidden visibility. The new
   module is loaded once to check its descriptor and game ID.

Game files live in the profile's `Game/` folder. On Mac that's
`~/Library/Application Support/Pokemon XD Recomp/Game`, the same profile the
previous private app used, so saves and settings carry over. `Game/ready.txt`
records the DOL SHA-1 and the release's recompiler build ID. If an update
changes the translator, toolchain, module sources or build flags, the build ID
changes; the next launch then rebuilds native code from the existing extraction
without asking for the disc again. The log is `Logs/setup.log`.

**Game files** in the launcher can rebuild native code or switch to a different
disc image. `--disc PATH` starts setup from the command line, which is also used
for screenshots and automation.

## Native engine

The launcher starts the native source port ([`native-port.md`](native-port.md)) by
default when it finds a build. Packaged releases don't include the port yet, so they
still prepare and run the recomp.

- **When it appears.** **Display > Game engine** offers *Native* (the default)
  and *Recomp (older version)* only when `xd-native` and its renderer library
  (`libxdrender.so`, `libxdrender.dylib` or `xdrender.dll`) are in the same
  folder. The launcher looks, in order, at a path given with `--native PATH`, at
  its own folder, and then at the development build under the working directory
  (`build/port/guest`, or `build/port/guest-win` on Windows). `./xd settings` runs
  from the checkout, so a local port build is found without flags
  ([`find_native`](../frontend/game_setup.hpp)). If the port is missing, a saved
  *Native* choice falls back to the recomp and the saved choice is kept.
- **Settings.** `[Launcher] Backend = Native|Recomp` and `NativeMsaa = 1|2|4|8`
  in `xd-settings.ini`. These options are shared with the recomp: frame rate
  (`fps60`), screen shape (`widescreen`), fullscreen, resolution (`internal_scale`,
  N × 640×480) and texture filtering (`anisotropy`; *Game default* keeps the
  port's own value). Anti-aliasing applies only to the native port. The Dolphin
  renderer, vsync, title-bar FPS, volume, game speed, replacement textures, the
  controller pages and recovery snapshots apply only to the recomp, so they are
  greyed out while *Native* is selected.
- **Play.** The launcher writes `native.ini` (see
  [`native_ini`](../frontend/settings.hpp)) into the profile's `native` folder
  (development: `build/user/native/`; packaged Mac app:
  `~/Library/Application Support/Pokemon XD Recomp/native/`). It then starts
  `xd-native --config <that file> --user <that folder>` and logs to
  `Logs/native.log`. Disc and card paths in the file are absolute. The port keeps
  its own raw memory card (`native/MemoryCardA.USA.raw`) and controller
  profiles. Card backups don't cover that card yet. This path never writes Dolphin
  configuration.
- **Starting the port.** [`launch.hpp`](../frontend/launch.hpp) holds the Play
  path (`xd::start_native`) and the process code: `posix_spawn` and `waitpid` on
  Linux and macOS, `CreateProcessW` and the process handle on Windows (stdout and
  stderr appended to the log, no console window, exit polled without blocking).

### Windows launcher (native only)

Windows has no recomp (ModernGekko has no Windows path here), so the Windows
launcher is built with `XD_NATIVE_ONLY`: it offers only *Native*, never
loads ModernGekko, and doesn't prepare a disc. Extract the disc to
`extracted/GXXE01` (or pass `--game DIR`) and build the port into
`build/port/guest-win` (`xd-native.exe`, `xdrender.dll` and the DLLs beside it).
If either is missing, the footer says so and Play explains what to do.

```bat
scripts\build-launcher-win.cmd test
build\launcher-win\Galeforce.exe --user-dir build\user
```

The script runs Visual Studio's `vcvars64.bat` (VS 2026 Community by default;
set `VCVARS` to use another), then CMake and Ninja on
[`frontend/launcher`](../frontend/launcher/CMakeLists.txt) into
`build/launcher-win`, and `test` runs the launcher unit tests (`game_setup`,
`saves`, `process`) with CTest. That project fetches the SDL3 (3.4.4) and Dear
ImGui (1.92.2b) commits pinned by ModernGekko's Dolphin vendor tree, as GitHub
archives checked by SHA-256, and links SDL statically: `Galeforce.exe` is one file
plus `Sys/Resources` (the Karla font and its notice). Run it from the checkout so
the development port build and `extracted/GXXE01` are found. Its manifest selects
the UTF-8 code page and per-monitor DPI awareness. It is a GUI program: output
goes to a redirected stream or the console it was started from, and otherwise a
fatal error opens a message box. `main.cpp` with `XD_NATIVE_ONLY` also compiles
on Linux (checked with `g++ -fsyntax-only`); configuring this CMake project on
Linux or macOS is untested.

`native_launch_check` starts the port through the same Play path, headless
(`XD_HEADLESS=1`), for a fixed number of frames, and checks the exit status and
the port's `options:` lines in `Logs/native.log`. Use a scratch profile, never
`build/user`:

```bat
build\launcher-win\native_launch_check.exe build\launcher-win\check-profile extracted\GXXE01 300
```

Measured on Windows 11 (December 2026): the check exited 0 in about 6 seconds
after 300 frames, with the renderer reporting 298 headless frames, and the
launcher rendered its Display and Performance pages offscreen (`--screenshot`).
Clicking Play in the window, a windowed (not headless) port started from the
launcher, controllers, fullscreen and gameplay from it are unverified.

## No platform SDK needed

The module needs very little from the C library: the generated code calls `fma`,
and the support code uses `memcpy`, `memset`, `calloc`, `free`, `fprintf` and
`ldexp`. Clang's own freestanding headers cover `stdint.h` and similar headers.
[`frontend/toolchain/include`](../frontend/toolchain/include) provides minimal
`string.h`, `stdlib.h`, `stdio.h` and `math.h`, so compilation uses `-nostdinc`
and never touches the Xcode or system SDK. On Mac the dylib is linked with
`-undefined dynamic_lookup`; the few library symbols resolve from the runtime
process when it loads the module. lld signs it ad hoc, as Apple Silicon requires.

## Building a release

```sh
./xd --jobs 8 translator
./xd --jobs 8 runtime
./xd release
```

[`package_release.py`](../scripts/package_release.py) produces
`build/release/stage/Galeforce.app` and `build/release/Galeforce-<version>-macOS-arm64.dmg`.
It downloads the pinned inputs into `.cache/release-tools` and checks each
SHA-256 on every run:

- LLVM 23.1.4 for macOS ARM64. Only `clang`, `lld` and clang's headers are kept.
  Unpacking needs `zstd`.
- `dtk` v1.8.4, the same pin the source setup assistant uses.
- License texts for LLVM and decomp-toolkit.

The bundle also contains the runtime, launcher and XD mod from the runtime
build, DolRecomp, the game-independent module sources, Dolphin's `Sys` data,
the default configs, and copies of the GPL texts and `NOTICE.md`. Before
signing, the packager refuses to continue if it finds a disc image, DOL,
`boot.bin`, translated tables, a game module, a save, or a `GXXE01`, `generated`
or `chunks` directory.

The app is signed ad hoc, not notarized. On first launch macOS blocks it; the
player opens it once from **System Settings > Privacy & Security > Open Anyway**
(or Control-click > Open on older macOS).

[`release.yml`](../.github/workflows/release.yml) builds on `macos-15` for
`v*` tags and manual runs, and uploads the image as a workflow artifact. For
tags it also checks that the tag matches `frontend/version.hpp`, and attaches
the image to a **draft** release using
[`release-notes.md`](release-notes.md). Publishing the draft is a separate
manual decision; see the [publication audit](publication-audit.md).

## Size and platform limits

The disk image is about 93 MiB; the installed app is about 365 MiB, almost all of
it clang (~196 MB) and lld (~146 MB) from the official LLVM build. A custom
AArch64-only toolchain build would shrink this considerably.

Releases are Apple Silicon only, because the official LLVM release ships macOS
ARM64 binaries. `game_setup.hpp` already has Linux compile/link branches
(`x86_64` target, `ld.lld`, version script), but there is no Linux package or CI
job yet, so the Linux path is untested. Windows needs a Windows runtime build
first.

## Verification so far

On an Apple Silicon Mac (2026-10-21), a release-built `Galeforce.app` was run against
a scratch profile with the retail RVZ. Extraction matched the reference
extraction byte for byte. Translation output matched the reference translation.
The C++ module tables matched the Python generator on real data. The full
setup took 199 s, about 3 minutes of which was compiling and linking. The bundled
runtime and XD mod booted the resulting module headless for 40 s:
1,821 frames, `native=700983628`, `fallback=35150` (the deliberately interpreted
hook ranges), `smc_failed=0`. Setup was then repeated through the packaged
launcher UI with `--disc` and a fresh profile; it finished with a matching
stamp. That module ran windowed on Metal from the packaged runtime and XD mod
for 50 s, reaching the health-and-safety screen at 59.9 FPS (2,274 frames,
`native=925269291`, `fallback=46386`, `smc_failed=0`).

Still unverified: a quarantined download on a fresh Mac (Gatekeeper and nested
tool launches), interactive file selection and drag-and-drop, gameplay past the
startup screens from the packaged app, and a hosted run of `release.yml`.

Headless runs sometimes stop at boot on an ImGui assertion reached through
Dolphin's shader-cache progress display. That happens with the reference module
too and is a pre-existing headless runtime issue; retry the headless run.
