# Mac existing-build updater and disc-free checks

`frontend/version.hpp` is the authoritative settings version. Change it once;
`settings.hpp`, `scripts/version.py`, the private app's Info.plist, and installer
build/package checks consume it. `python3 scripts/version.py` prints the version
without a game extraction or build.

On a prepared Mac source checkout, open `scripts/Install Mac.command`, or run:

```
python3 scripts/install_mac.py --project /path/to/xd-recomp
```

This is an installer for an existing local build, not a complete fresh-machine
bootstrap. Install the project's build dependencies, extract your own supported
retail USA disc and build your private module with `./xd build` first. The
installer verifies the extraction through `xd.py verify` (including main.dol
SHA-1), requires the existing Mac module, builds runtime/settings targets only,
checks the launcher version, and packages the local app. It never builds a game
module or downloads one. `Update Mac Settings.command` is a compatibility alias.
`Fix Mac Text.command` invokes the same installer in configuration-repair mode;
it backs up the dedicated GXXE01.ini before an atomic replacement.

Use the manual dependency initialization, dtk extraction, verification and build
steps in [README](../README.md) for a source clone. Root `Setup Mac.command`
is historical private setup: its ignored `extern/dtk` bundle is not supplied by
a clone. It is not the public fresh-machine entrypoint. The shared installer is
the current update path; historical private ZIP deliveries are not required.

Updates retain the previous app and changed source files under ignored
`build/installer-backup/<timestamp>`. On build, package, or version-check failure,
the installer restores overlaid source files and the previous app, retaining an
incomplete package for diagnosis. It does not delete or restore runtime build
outputs; rerun the installer after fixing a failure. Rollback handles reported
errors/interrupts, not power loss or forced process termination. Run only one
installer at a time with the game and settings closed. No save state is loaded.
The app keeps using `~/Library/Application Support/Pokemon XD Recomp`; the
installer does not touch Dolphin profiles or restore saves.

The generated `build/mac/Pokemon XD.app` includes extracted disc assets and a
native game module. It is private and must never be uploaded as a public release.
The CI workflow only checks source and synthetic fixtures and uploads no app or
artifact. The public source terms are [GPL-3.0-only](../LICENSE), with
[dependency notices](../NOTICE.md). Real Mac validation remains pending; these
terms and checks do not establish public binary eligibility.

Run `python3 scripts/check_portable.py` on Linux/WSL with Python 3, Bash, and a
C++20 compiler. It uses only the pinned nonrecursive ModernGekko source checkout,
compiles the existing settings, saves, widescreen, camera, enhancements, gameplay,
and camera range tests, syntax-checks Mac
wrappers, and tests version consistency plus synthetic installer/package success
and rollback. No discs, extraction, generated code, module, saves, or game boot
are needed. Tests write executables only under ignored `build/portable-tests`.

Verified on Windows Python and WSL Ubuntu. Actual macOS compilation, codesigning,
Finder dialogs/launching, installed-app behavior, and in-game execution remain
pending. No boot/frame progress or native/fallback execution measurements were
performed by these source/packaging checks.
