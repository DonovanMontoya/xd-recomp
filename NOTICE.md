# License and third-party notices

The XD-specific source, scripts, and tests in this repository are distributed
under the GNU General Public License, version 3 only (`GPL-3.0-only`). See
[LICENSE](LICENSE). Copyright remains with the respective authors and
contributors. This notice does not replace existing copyright or license notices.

This program is free software: you can redistribute it and/or modify it under
the terms of the GNU General Public License as published by the Free Software
Foundation, version 3. This program is distributed without any warranty; without
even the implied warranty of merchantability or fitness for a particular purpose.
See the license for the full terms.

## Dependencies and origins

- The project is based on ExpansionPak's
  [ModernGekko-Template](https://github.com/ExpansionPak/ModernGekko-Template).
  Preserve notices on inherited files.
- [ModernGekko](https://github.com/ExpansionPak/ModernGekko) is pinned under
  `lib/ModernGekko`; its GPLv3 text is in `lib/ModernGekko/LICENSE`.
- [DolRecomp](https://github.com/ExpansionPak/DolRecomp) is pinned under
  `lib/DolRecomp`; its GPLv3 text is in `lib/DolRecomp/LICENSE`.
- ModernGekko pins [RecompCore](https://github.com/ExpansionPak/RecompCore),
  derived from Dolphin, at `lib/ModernGekko/vendor/dolphin`. Its `COPYING`,
  file-level notices, and dependency licenses retain their respective terms.
- The [xd-decomp](https://github.com/DonovanMontoya/xd-decomp) decompilation is
  pinned under `lib/xd-decomp` for the experimental native port, with its pinned
  [musyx](https://github.com/AxioDL/musyx) submodule. Both are CC0 1.0; see their
  `LICENSE` files. Host-port edits are kept as patches in `port/patches/xd-decomp`.
  The decomp's data initializer headers are generated locally from the supplied
  retail executable and, like any port binary built from them, are not distributed.
- [Aurora](https://github.com/encounter/aurora) (MIT) is pinned under `lib/aurora` and
  renders the native port. Its `LICENSE` and its dependencies' notices are in its
  source tree.
- The native launcher downloads contain SDL 3 (zlib license), Dear ImGui (MIT) and the
  Karla font (OFL), with their texts in `Launcher licenses`.
- Dear ImGui, SDL, fmt, and other transitive dependencies retain their upstream
  licenses. Their notices remain in the pinned dependency source trees; this
  project-wide notice does not relicense them.
- Galeforce release bundles additionally contain unmodified `clang` and `lld` from the
  official LLVM 23.1.4 release (Apache-2.0 WITH LLVM-exception) and
  [decomp-toolkit](https://github.com/encounter/decomp-toolkit) `dtk` v1.8.4
  (MIT or Apache-2.0). `scripts/package_release.py` copies their license texts,
  this notice, and the GPL texts into the app's `Resources/Licenses`.
- The launcher uses the pinned Dear ImGui Karla font. `frontend/target.cmake`
  copies the font and its existing notices into the runtime Sys resources.
  The font retains its SIL Open Font License terms.

The list above identifies major components, not an exhaustive inventory of every
transitive dependency. Preserve the complete applicable notices when packaging
or redistributing software. Local CMake-generated modifications to loader and
renderer sources are described in `frontend/hooks.cmake`, `frontend/widescreen.cmake`,
and the associated source; upstream submodule sources remain pinned.

## Original game inputs

This license grant covers project software, not Pokemon XD game code, extracted
assets, disc images, generated translations of the game, native game modules, or
saves. No rights to those materials or to Nintendo/Pokemon trademarks are granted.
They are not part of the public source distribution. Supply your own supported
disc locally. Do not upload the privately generated Mac app, which contains game
assets and a game module, as a public source release.
