# First-time setup

Setup turns your own disc image into a game built on your computer. Everything runs
locally: the disc is not sent anywhere, and nothing from the game is downloaded.

This page is about the native port. For the older recompiled version, see
[the last section](#the-older-version).

## What you need

- A 64-bit Windows PC, an Apple Silicon Mac, or x86-64 Linux.
- Your retail USA disc image: `.rvz`, `.iso` or `.gcm`, game ID `GXXE01`,
  revision 0. Extract ZIP or 7z archives first.
- About 14 GB of free space while it builds, and an internet connection. On
  Windows and Mac, setup downloads about 1 GB of build tools.
- Python 3.11 or newer, Git and a C++ compiler. Setup checks for them and tells you
  what is missing:

| | Python | Git and compiler |
|---|---|---|
| Windows | An install button | Install buttons (Git; Visual Studio Build Tools, about 7 GB) |
| Mac | From python.org or Homebrew | An install button for Apple's Command Line Tools, which include both |
| Linux | From your distribution | One command to copy, for apt, dnf or pacman. It includes LLVM 18 |

Setup installs CMake and Ninja inside the project's `.cache` folder, and on Windows
and Mac LLVM 18 too. Your own versions are left alone. If LLVM 18 with its
development files is already installed, setup uses it and skips the download.

Linux needs LLVM 18 from your distribution. Ubuntu 24.04 has it, and that is the
system setup was tested on. Where the package is missing, as on current Arch, install
LLVM and Clang 18 another way (apt.llvm.org has them for Debian and older Ubuntu) and
set `XD_LLVM` to that folder before opening setup.

## Download Galeforce and choose your disc

1. Get the file for your computer from the
   [releases page](https://github.com/DonovanMontoya/xd-recomp/releases) and unpack it.
   Keep the folder together.
2. Open Galeforce. The release notes say how to get past the warning for unsigned apps.
3. Install anything it lists as missing, then choose or drop your disc image. Setup
   starts by itself and shows its steps in the same window.
4. When it finishes, choose **Play**.

Galeforce reads your disc image where it is and never changes it. **Game files** has
**Update or rebuild** and **Add shortcut**.

## Or start from a source clone

A clone has no launcher yet, so setup shows its steps on a page in your browser. The page
is served by your own computer.

```sh
git clone https://github.com/DonovanMontoya/xd-recomp.git
```

Use a Git clone, not the source ZIP. Setup fetches the pinned sources through Git.

- **Windows:** double-click `Setup Windows.cmd`.
- **Mac:** double-click `Setup Mac.command`.
- **Linux:** run `sh 'Setup Linux.sh'` in the project folder.

Keep the window that opens until setup is done. If the browser doesn't open, use
the address printed there. Opening the setup file again returns to the same page.

1. Fix anything the page lists as missing.
2. Choose or drop your disc image. Setup starts by itself.
3. When it finishes, select **Open the launcher**, then **Play**.

The page can also add a shortcut to the launcher.

To do the same without a browser, give the disc on the command line. It is then
read where it is, without a copy:

```sh
python3 scripts/setup.py --disc "/path/to/disc.rvz"
```

## What setup does

| Step | |
|---|---|
| Extract and check your disc | Extracts to `extracted/GXXE01` and checks the SHA-1 of `main.dol` |
| Get the build tools | CMake, Ninja and LLVM 18, each checked against a pinned hash or version |
| Get the source code | The decompiled game source and the renderer, at pinned commits |
| Build the game | Compiles about 1,200 files and links `xd-native` |
| Build the renderer | Compiles the graphics library |
| Build the launcher | And, on a Mac, wraps it as an app |

Your original disc image is never changed. The browser page works on a copy inside the
project and deletes it when setup finishes; Galeforce and `--disc` need no copy.

## Updating

```sh
git pull
```

Then choose **Game files**, **Update or rebuild** in Galeforce, or open the setup file
again. It reuses what is still current and rebuilds the rest. Saves
and settings are in `build/user`, which setup does not touch.

## Stopping and problems

**Cancel setup** (**Stop** on the page) ends the current step. Finished work, your disc and your saves are kept, and
starting again continues from there. Closing Galeforce stops it too; closing only a
browser tab does not.

- **A step failed:** choose **Show setup log** (**Details** on the page). The full log is
  `build/setup/setup.log`. Remove personal paths before sharing it.
- **A download failed its check:** the file is not used. Start again.
- **"The existing extracted/GXXE01 directory does not pass verification":** setup
  never replaces an extraction it didn't recognise. Move that folder away and retry.
- **"This folder's path is too long":** Windows build tools stop at 260 characters.
  Move the project folder somewhere short, such as `C:\Galeforce`.
- **Windows blocks the game after setup:** Smart App Control blocks unsigned
  programs, and anything built on your own computer is unsigned. Setup warns when
  it is on. Windows Security, under App & browser control, shows its setting.
- **Your antivirus blocks a file during the build:** this happened once in testing.
  Windows Defender's machine-learning check flagged `xdlower.exe`, a tool setup
  compiles from this project's source (`port/tools/xdlower`). Other builds of the same
  source passed. Setup never changes antivirus settings; start it again to build the
  file afresh.
- **Don't delete `build/user`** to fix a build. It holds your saves.

## What stays private

The disc copy, extraction, built game and logs stay in folders that Git ignores
(`iso`, `extracted`, `.cache`, `build`). The built game contains game code, so don't
share it. The page answers only this computer, at an address with a random path.

## The older version

The recompiled version runs on Mac and Linux. Its setup is the same page:

```sh
python3 scripts/setup.py --older
```

It also needs `pkg-config` and a C++23 compiler (Xcode Command Line Tools, or GCC 13
or newer). On Ubuntu and Mint, `python3 scripts/local-sdk.py` can download the
development packages into `.cache/sdk` without installing them.

On a Mac it makes `build/mac/Pokemon XD.app`; on Linux, open it later with
`./xd settings`. Saves are in `build/user`, or in
`~/Library/Application Support/Pokemon XD Recomp` for the packaged Mac app. Manual
commands are in [the build pipeline](build-pipeline.md). A downloadable launcher for
Apple Silicon is described in [the Galeforce app](galeforce-app.md).
