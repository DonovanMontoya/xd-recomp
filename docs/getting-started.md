# First-time setup

On an Apple Silicon Mac, the [Galeforce app](galeforce-app.md) prepares your disc without
a source checkout or compiler. This guide covers building from source.

The setup assistant opens in your browser, but runs on your computer. It accepts
your disc image, verifies the extracted executable, prepares the local build,
and opens the game settings. It does not download a game or send your disc to a
remote service.

This remains a source alpha. The assistant removes the separate extraction-tool
installation and build commands; it does not remove the need for a compiler or
platform development libraries. Native Windows game setup is not available yet.

## Before opening setup

Use a 64-bit Mac or Linux machine and your retail USA XD image (`.rvz`, `.iso`,
or `.gcm`, game ID `GXXE01`, revision 0). Extract ZIP/7z archives first. Keep
several gigabytes free for the imported disc, extracted data, dependencies, and
compiled output; the first build can take a while.

You need Python 3.11 or newer, Git, a C11/C++23 compiler, and `pkg-config`.
Setup checks these basic tools and compiles a small compiler check. It installs
CMake 4.4.4 and Ninja 1.13.0 into `.cache/tools-venv`, without modifying your
system Python packages. Linux Python installations may need their distribution's
`python3-venv` package.

On macOS, install Xcode Command Line Tools (`xcode-select --install`) and a recent
Python from python.org or your package manager. If you use Homebrew,
`brew install python pkg-config` provides Python and pkg-config. Setup includes
the usual Intel and Apple Silicon Homebrew paths when looking for tools.
Current Mac build/launch behavior still needs device verification.

On Linux, use a recent compiler (GCC 13 or newer is the established baseline).
The runtime also needs platform development libraries. On Ubuntu/Mint, the
existing `python3 scripts/local-sdk.py` helper can download development packages
into `.cache/sdk`; corresponding system runtime libraries must already exist.
It uses `apt-get download` and does not install system packages. Other
distributions should use their own development packages. A missing library
reported by CMake still needs attention; the assistant does not run sudo or
silently install system packages.

## Get the source once

```sh
git clone https://github.com/DonovanMontoya/xd-recomp.git
cd xd-recomp
```

Use a Git clone, not GitHub's source ZIP. The assistant fetches the pinned
submodules through Git when you start setup. No separate manual submodule or
dtk command is needed for this path.

## Open the assistant

- **Mac:** open `Setup Mac.command` in the checkout. It opens Terminal and your
  default browser. Keep that Terminal window open.
- **Linux:** run `sh 'Setup Linux.sh'` from the checkout.
- **Either:** `./xd setup` or `python3 scripts/setup.py` opens the same assistant.

If the browser doesn't open, use the local URL printed in Terminal. It has a
random session path and changes when the assistant restarts. You do not need an
account or internet access to that page; the build/tool downloads do need an
internet connection.

1. Resolve anything listed under **Check this computer**.
2. Select or drop your USA disc image into **Choose your game**. The browser
   copies it to an ignored directory inside the checkout, with copy progress.
   Existing imports are not overwritten. If a verified extraction already
   exists, you can skip this step.
3. Select **Prepare game**. The page shows
   extraction/verification, build-tool setup, compiler checking, dependency
   fetching, game/runtime building, and finishing. Expand **Build details** for
   command output.
4. Select **Open settings**, keep the original defaults for the first test,
   configure your controller if needed, then choose **Save & play**.

On Mac, finishing uses the existing rollback-capable installer to package the
private local app at `build/mac/Pokemon XD.app`. That installer can open the app
when it finishes. Once prepared, opening that app is the normal play path. On
Linux, use `./xd settings` for later launches. There is no need to run the full
setup before each session.

The settings launcher includes graphics, controls, audio, and optional game
enhancements. Try optional previews individually after establishing that the
original settings work. [Texture packs](texture-packs.md) have their own setup
guide. Most options apply on the next game launch; settings is not an in-game
overlay.

## Stopping and retrying

**Stop build** requests termination of the active build process group. It keeps
the imported disc, saves, and completed build files. Reopen setup and retry to
reuse them. A download can take until the next read/timeout to stop. Closing the
browser tab alone does not stop setup; return to the printed URL while its
Terminal process is running. Ctrl+C in that Terminal stops the assistant and
requests build cancellation.

The last selected imported disc is remembered under `build/setup`. Incomplete
extractions are moved to `build/setup/incomplete-extraction-*` so a retry doesn't
mistake them for a valid game. An existing final `extracted/GXXE01` that fails
verification is left unchanged: move it aside after checking its contents, then
retry. The assistant never silently replaces an existing final extraction or
your original disc.

The full setup log is `build/setup/setup.log`. For a compiler/library error,
read the first relevant diagnostic in **Build details**, install the missing
prerequisite, then retry. Don't delete `build/user` to fix a build: it holds the
development saves/profile. For downloads, confirm connectivity to GitHub and
PyPI. A failed extraction-tool checksum is a hard failure; the tool is not run.

## What stays private

Imports are stored under `iso/setup-import/<unique-id>/`. Extraction, generated
code, modules, logs, and the local Mac app remain in ignored paths. Development
saves/configuration use `build/user`; the Mac app uses its dedicated
`~/Library/Application Support/Pokemon XD Recomp` profile. Your separate Dolphin
installation is not used as a target for these writes.

The assistant listens only on loopback and accepts its session path and local
origin. It isn't a remote installer or hosted upload service. Don't expose the
port through a proxy or share its session URL. Keep logs and disc files out of
public issues; summarize errors with personal paths removed.

## Validation limits

Synthetic tests cover import interruption, filename containment, duplicate
imports, remembered paths, verified tool caching, wrong-disc failure staging,
build failures, save preservation, and local HTTP routing. The real Linux dtk
download/hash/version path and disc-info lookup were checked against a local
GXXE01 RVZ. Browser rendering and prerequisite display were inspected.

This does not establish a fresh-machine full build, Mac interaction, game boot,
frame progress, native/fallback counts, or gameplay correctness. Those remain
separate device/runtime tests. Advanced/manual commands are documented in
[the build pipeline](build-pipeline.md).
