#!/usr/bin/env python3
"""Compare real SDL/ImGui captures at 1x and simulated Retina 2x (needs Pillow)."""
import argparse
import configparser
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
from PIL import Image, ImageChops

ROOT = Path(__file__).resolve().parents[1]
RUNTIME = ROOT / 'lib/ModernGekko/build'
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--executable', type=Path, default=RUNTIME / 'xd-settings')
parser.add_argument('--output-dir', type=Path, default=ROOT / 'build/retina')
args = parser.parse_args()
output = args.output_dir.resolve()
output.mkdir(parents=True, exist_ok=True)
with tempfile.TemporaryDirectory(dir=ROOT / 'build') as temporary:
    user = Path(temporary)
    shutil.copy2(ROOT / 'config/config.ini', user / 'config.ini')
    (user / 'xd-settings.ini').write_text('[Launcher]\nWidescreen = True\nFramerate = 1\n')
    for scale in (1, 2):
        shutil.copy2(ROOT / 'config/config.ini', user / 'config.ini')
        subprocess.run([
            str(args.executable.resolve()), '--runner', str(RUNTIME / 'moderngekko-run'),
            '--game', str(ROOT / 'extracted/GXXE01'), '--module', str(ROOT / (
                'build/module/gGXXE01_recomp.dylib' if sys.platform == 'darwin'
                else 'build/module/gGXXE01_recomp.so')),
            '--user-dir', str(user), '--screenshot', str(output / f'scale{scale}.bmp'),
            '--screenshot-scale', str(scale), '--pointer-test',
        ], env={**os.environ, 'SDL_VIDEODRIVER': 'dummy', 'SDL_RENDER_DRIVER': 'software'},
            check=True, timeout=30)
        saved = configparser.ConfigParser()
        saved.read(user / 'config.ini')
        assert saved.getboolean('Video', 'fullscreen'), f'{scale}x pointer toggle/save failed'
        print(f'{scale}x SDL mouse events toggled fullscreen and saved successfully')
    original = Image.open(output / 'scale1.bmp').convert('RGB')
    retina = Image.open(output / 'scale2.bmp').convert('RGB')
    assert retina.size == (original.width * 2, original.height * 2)
    normalized = retina.resize(original.size, Image.Resampling.LANCZOS)
    original.save(output / 'scale1.png')
    retina.save(output / 'scale2.png')
    normalized.save(output / 'scale2-normalized.png')
    difference = ImageChops.difference(original, normalized)
    r, g, b = difference.split()
    difference = ImageChops.lighter(ImageChops.lighter(r, g), b)
    # Rasterization may change with density; large coordinate/clipping errors
    # affect many more pixels than antialiasing around individual glyphs.
    for name, box in [('header', (0, 0, original.width, 110)), ('settings', (0, 110, original.width, original.height-108)),
                      ('buttons', (0, original.height-108, original.width, original.height))]:
        region = difference.crop(box)
        error = sum(region.histogram()[41:]) / (region.width * region.height)
        print(f'{name}: {error:.3%} large pixel differences')
        assert error < .035, f'{name}: Retina geometry or clipping differs ({error:.3%})'
print('1x and 2x settings layout and clipping align.')
