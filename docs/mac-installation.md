# Mac source installer and disc-free checks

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

Source update bundles can contain a top-level `Update Mac Settings.command` and
`payload/frontend/*` plus `payload/scripts/{xd.py,package_mac.py,version.py,install_mac.py}`.
Use the current wrapper; the old wrapper does not know about the shared version.
Include only the frontend source files (.c, .cpp, .h, .hpp, .cmake) and their .md audit notes. The wrapper runs
the bundled installer and asks for the existing checkout. For command-line use:

```
python3 payload/scripts/install_mac.py --project /path/to/xd-recomp --payload payload
```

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
artifact. Public release still requires licensing/release-model decisions and
real Mac validation; this change does not establish public binary eligibility.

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
