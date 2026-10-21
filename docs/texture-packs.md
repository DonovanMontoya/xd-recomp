# Texture packs

The runtime retains Dolphin's replacement-texture loader. The launcher exposes
its enable switch and opens the XD texture directory. No texture pack is shipped
with this project, and no real pack has been verified as part of the current
release-readiness checks.

## Install a pack

1. Obtain a Dolphin-format pack compatible with retail USA XD (`GXXE01`).
2. In the launcher, open **Game → Fast-forward and texture packs → Open texture
   folder**.
3. Extract the pack's texture files into that folder. Keep the pack's texture
   filenames intact; named subdirectories inside the game folder are fine.
4. Enable **Load replacement textures**, then choose **Save & play**. Restart
   the game when changing packs or comparing enabled/disabled behavior.

The folder is under this project's profile, not your separate Dolphin profile:

| Launch path | Texture directory |
| --- | --- |
| Development checkout | `build/user/Load/Textures/GXXE01/` |
| Packaged Mac app | `~/Library/Application Support/Pokemon XD Recomp/Load/Textures/GXXE01/` |

Extract the pack rather than leaving a ZIP/7z archive in the folder. Avoid an
extra outer pack/game folder that leaves the actual textures outside the
game-ID directory. The simplest arrangement is:

```text
Load/Textures/GXXE01/
  pack-subfolder/
    tex1_<pack-provided-name>.png
```

The example filename is a placeholder, not a valid texture identity. Keep the
actual hash-based filenames provided by the pack author.

## Supported path through the source

[`Settings::save`](../frontend/settings.hpp) writes this switch to
`Config/GFX.ini`:

```ini
[Settings]
HiresTextures = True
```

ModernGekko sets the requested user directory before its UI/runtime initialization.
The pinned RecompCore loader in
[`HiresTextures.cpp`](../lib/ModernGekko/vendor/dolphin/Source/Core/VideoCommon/HiresTextures.cpp)
looks under the user load-texture path for the running game ID. It recursively
searches selected game directories for PNG and DDS files and indexes recognized
`tex1_` names. Replacement selection uses calculated texture identities, with
some wildcard matching supported by the pinned loader. Ordinary image filenames
such as `eevee.png` do not establish a match to a guest texture.

This supports the Dolphin replacement-texture route; it does not mean every
Dolphin resource pack, graphics mod, shader pack, or patched DOL is compatible.
A pack containing executable changes conflicts with the verified-input/code-hash
assumptions. Keep the original DOL and disc data unchanged.

Texture replacement is independent of render resolution, widescreen, and 60 FPS.
A larger replacement can improve texture detail, but it does not add model
geometry or fix a stretched layout. High-resolution packs can increase memory
use and loading cost; measure them separately from the original-texture baseline.

## If the pack does not appear

- Confirm the launcher opened the user directory used by this game process.
  The standalone Dolphin texture directory is not automatically shared.
- Check `GXXE01`, archive extraction, PNG/DDS files, and original `tex1_` names.
- Test one pack at a time. Duplicate replacement names can conflict.
- Compare a scene the pack actually replaces; some packs cover only part of XD.
- Recheck the enable switch after saving, then restart. Keep XD's full
  texture-cache hashing workaround enabled for its dynamic font textures.
- Record backend, pack version, scene, and memory/performance changes. Current
  Mac/backend compatibility needs actual testing, not just configuration checks.

The portable settings test verifies persistence of the switch. It does not load
or display a real replacement. A full acceptance check should load a known
replacement, observe the expected texture, switch the option off, and confirm
the original returns while saves and other settings remain intact. Keep packs
and game-asset captures out of Git and public diagnostic uploads.
