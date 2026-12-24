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

## What has been tested

- **Linux:** a scripted playthrough finished the main story, credits included, with
  the original picture and with widescreen and 60 FPS, on a software renderer.
- **Windows:** the opening through the lab, and saving and loading. Fixes for a crash
  on exit and a slow first start still need a test on a real graphics card.
- **Mac:** plays in a window with Metal. The current one-step setup has not been run
  on a Mac yet.
- Full playthroughs on Windows and Mac, and physical controllers, are untested.
- **The downloads:** each one starts and shows the setup screen in automated checks. On
  Windows, a full setup from the download took about 5 minutes, and the game it built
  ran. Opening one on a new computer has not been tested.

For bugs, include your system, graphics card, settings and what you did. Remove
private paths from logs, and never attach disc images, saves or the built game.
