**Early development.** Galeforce is the launcher for a native PC, Mac and Linux port
of **Pokémon XD: Gale of Darkness**. Expect bugs and unfinished parts.

These downloads contain the project's source and a prebuilt launcher. They contain
no game data and no game code: setup builds the game on your computer from your own
retail **USA** disc image (`.rvz`, `.iso` or `.gcm`, game ID `GXXE01`).

## Install

You need about 14 GB free and an internet connection. Setup tells you if Python, Git
or a compiler is missing and how to get it.

1. Download the file for your computer and unpack it. Keep the folder together. On
   Windows, use a short path such as `C:\Galeforce`; setup refuses very long ones.
2. Open Galeforce:
   - **Windows:** open `Galeforce.exe`. It isn't signed, so Windows may ask you to
     choose **More info**, then **Run anyway**. Smart App Control, where it is on,
     blocks the launcher and the game you build.
   - **Mac (Apple Silicon):** the app isn't notarized. First type
     `xattr -dr com.apple.quarantine` and a space in Terminal, drag the unpacked
     folder onto the window and press Return. Then open Galeforce.
   - **Linux (x86-64):** run `./Galeforce`.
3. Choose or drop your disc image. Galeforce installs what is missing, builds the game
   and shows its progress.
4. When setup finishes, choose **Play** in Galeforce.

To update later, run `git pull` in the folder, then choose **Game files** and
**Update or rebuild** in Galeforce. Saves and
settings are in `build/user`.

## New in 0.1.1

- Setup runs inside Galeforce. It no longer opens a browser.
- **Game files** can update or rebuild the game, and add a shortcut.
- Movies keep their shape in widescreen.
- Fixed a crash whenever the game closed on Linux with an NVIDIA card, and a rare one on
  Mac.
- Fixed setup failing for good after it was cancelled at the wrong moment, and
  "Permission denied" messages from the Mac's `xattr` step.

## What has been tested

- **Linux:** a scripted playthrough finished the main story, credits included, with
  the original picture and with widescreen and 60 FPS, on a software renderer. On a
  GTX 1060, the title through the lab drew correctly offscreen. Widescreen and 60 FPS
  there ran at about 58 FPS in battle and 50 in the lab. AMD and Intel graphics are
  untested.
- **Windows:** the opening through the lab, and saving and loading. Fixes for a crash
  on exit and a slow first start still need a test on a real graphics card.
- **Mac:** plays in a window with Metal. The rare crash on close was not seen again in
  60 offscreen runs, but the fix has not been tried in a window.
- **Setup:** a full setup through the launcher finished in about 6 minutes on Windows,
  4 on Ubuntu 24.04 and 7 on a Mac that already had LLVM 18. Updating and cancelling
  also worked. Fedora and Arch are untested.
- Full playthroughs on Windows and Mac, and physical controllers, are untested.

For bugs, include your system, graphics card, settings and what you did. Remove
private paths from logs, and never attach disc images, saves or the built game.
