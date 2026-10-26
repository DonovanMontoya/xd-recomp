#!/usr/bin/env python3
"""Build the distributable Galeforce launcher. It contains no game data or game code.

Players select their own disc on first launch; the app extracts it and builds the
native game module locally with the bundled, pinned toolchain.
"""

import argparse
import hashlib
import os
from pathlib import Path
import plistlib
import shutil
import subprocess
import sys
import tarfile
from urllib.request import urlopen

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'scripts'))
from install_mac import check_version  # noqa: E402
from setup import DTK_HASHES, DTK_VERSION, digest, dtk_asset  # noqa: E402
from version import settings_version  # noqa: E402
from module_support import prepare as prepare_module_support, prepare_cpu_header  # noqa: E402

VERSION = settings_version(ROOT)
RUNTIME_BUILD = ROOT / 'lib/ModernGekko/build'
CHASSIS = ROOT / 'lib/ModernGekko/vendor/dolphin'
TRANSLATOR = ROOT / 'lib/DolRecomp/build/dolrecomp'
CACHE = ROOT / '.cache/release-tools'
OUTPUT = ROOT / 'build/release'
LLVM_VERSION = '23.1.4'
LLVM_MAJOR = LLVM_VERSION.split('.')[0]
LLVM_ASSETS = {
    'macos-arm64': (f'LLVM-{LLVM_VERSION}-macOS-ARM64.tar.zst',
                    '0f8b0db925ab54a63028d788e85b14abaa25492e9608819728c17f6786948da4'),
}
LICENSES = {
    'LLVM.txt': (f'https://raw.githubusercontent.com/llvm/llvm-project/llvmorg-{LLVM_VERSION}/llvm/LICENSE.TXT',
                 '8d85c1057d742e597985c7d4e6320b015a9139385cff4cbae06ffc0ebe89afee'),
    'decomp-toolkit-MIT.txt': (f'https://raw.githubusercontent.com/encounter/decomp-toolkit/{DTK_VERSION}/LICENSE-MIT',
                               '544ffe9befaefa6b59ab1fdde58789069ba7c1b65432bdea273a16b2117909b7'),
    'decomp-toolkit-Apache.txt': (f'https://raw.githubusercontent.com/encounter/decomp-toolkit/{DTK_VERSION}/LICENSE-APACHE',
                                  'fd363f1eb5135402a2e66f4a6173e6eff06daabe79d150acd7c669d33b985b4e'),
}
# Game inputs and anything derived from them; none may appear in a release.
PRIVATE_NAMES = {'main.dol', 'boot.bin', 'bi2.bin', 'fst.bin', 'apploader.img', 'generated.h',
                 'generated_smc.txt', 'module_tables.inc'}
PRIVATE_SUFFIXES = {'.iso', '.rvz', '.gcm', '.ciso', '.gcz', '.wia', '.nfs', '.dol', '.rel', '.gci', '.sav', '.raw'}


def fetch(url, target, expected):
    """Download once into the cache; every use re-verifies the pinned SHA-256."""
    if not target.is_file():
        target.parent.mkdir(parents=True, exist_ok=True)
        temporary = target.with_name(target.name + '.download')
        print(f'Downloading {url}', flush=True)
        with urlopen(url, timeout=120) as source, temporary.open('wb') as output:
            shutil.copyfileobj(source, output, 1024 * 1024)
        temporary.replace(target)
    if digest(target) != expected:
        raise SystemExit(f'{target} failed its SHA-256 check; delete it and retry.')
    return target


def platform_key():
    if sys.platform == 'darwin' and os.uname().machine == 'arm64':
        return 'macos-arm64'
    raise SystemExit('Release packaging currently supports Apple Silicon Macs only.')


def toolchain(key, destination):
    """Extract only the compiler, linker and compiler headers from the LLVM release."""
    name, expected = LLVM_ASSETS[key]
    archive = fetch(f'https://github.com/llvm/llvm-project/releases/download/llvmorg-{LLVM_VERSION}/{name}',
                    CACHE / name, expected)
    prefix = name.removesuffix('.tar.zst') + '/'
    wanted = {prefix + f'bin/clang-{LLVM_MAJOR}': 'bin/clang', prefix + 'bin/lld': 'bin/lld'}
    headers = prefix + f'lib/clang/{LLVM_MAJOR}/include/'
    zstd = shutil.which('zstd') or shutil.which('zstd', path='/opt/homebrew/bin:/usr/local/bin')
    if not zstd:
        raise SystemExit('Install zstd to unpack the LLVM release (brew install zstd).')
    process = subprocess.Popen([zstd, '--long=31', '-dc', str(archive)], stdout=subprocess.PIPE)
    found = set()
    with tarfile.open(fileobj=process.stdout, mode='r|') as stream:
        for member in stream:
            if member.isfile() and (member.name in wanted or member.name.startswith(headers)):
                relative = wanted.get(member.name) or 'lib/clang/' + member.name.removeprefix(prefix + 'lib/clang/')
                target = destination / relative
                target.parent.mkdir(parents=True, exist_ok=True)
                with stream.extractfile(member) as source, target.open('wb') as output:
                    shutil.copyfileobj(source, output)
                target.chmod(0o755 if relative.startswith('bin/') else 0o644)
                found.add(member.name if member.name in wanted else 'headers')
    if process.wait() or found != set(wanted) | {'headers'}:
        raise SystemExit('The LLVM release did not contain the expected compiler files.')
    for flavour in ('ld64.lld', 'ld.lld'):
        (destination / 'bin' / flavour).symlink_to('lld')
    shutil.copytree(ROOT / 'frontend/toolchain/include', destination / 'include')


def support(destination):
    """Game-independent module sources compiled together with the player's translation."""
    destination.mkdir(parents=True)
    # Also writes the version script with the direct-call export.
    prepare_module_support(CHASSIS / 'module-template/module_export.c', destination)
    shutil.copy2(CHASSIS / 'Source/Core/Core/PowerPC/StaticRecomp/StaticRecompABI.h', destination)
    for part in ('include/core', 'src/core'):
        shutil.copytree(CHASSIS / 'GXRuntime' / part, destination / 'GXRuntime' / part,
                        ignore=shutil.ignore_patterns('__pycache__'))
    prepare_cpu_header(CHASSIS / 'GXRuntime/include', destination / 'GXRuntime/include')


def build_id(resources):
    """Identifies everything that affects the built module; a change triggers a rebuild."""
    hasher = hashlib.sha256()
    for base in ('tools/dolrecomp', 'recomp', 'toolchain'):
        path = resources / base
        files = [path] if path.is_file() else sorted(p for p in path.rglob('*') if p.is_file() and not p.is_symlink())
        for file in files:
            hasher.update(str(file.relative_to(resources)).encode() + b'\0' + digest(file).encode())
    hasher.update((ROOT / 'frontend/game_setup.hpp').read_bytes())
    return hasher.hexdigest()[:20]


def audit(stage):
    problems = []
    for path in stage.rglob('*'):
        if path.name in PRIVATE_NAMES or path.suffix.lower() in PRIVATE_SUFFIXES or path.name.startswith('gGXXE01_recomp'):
            problems.append(path)
        if path.is_dir() and path.name in ('GXXE01', 'generated', 'chunks'):
            problems.append(path)
    if problems:
        raise SystemExit('Refusing to package game data:\n' + '\n'.join(map(str, problems)))


def require(path):
    if not path.is_file():
        raise SystemExit(f'Missing {path}; run ./xd translator and ./xd runtime first.')
    return path


def stage_resources(resources, key):
    tools = resources / 'tools'
    tools.mkdir(parents=True)
    shutil.copy2(require(TRANSLATOR), tools / 'dolrecomp')
    asset = dtk_asset()
    dtk = fetch(f'https://github.com/encounter/decomp-toolkit/releases/download/{DTK_VERSION}/{asset}',
                CACHE / DTK_VERSION / asset, DTK_HASHES[asset])
    shutil.copy2(dtk, tools / 'dtk')
    (tools / 'dtk').chmod(0o755)
    toolchain(key, resources / 'toolchain')
    support(resources / 'recomp')
    shutil.copytree(RUNTIME_BUILD / 'Sys', resources / 'Sys')
    shutil.copytree(ROOT / 'config', resources / 'Defaults')
    licenses = resources / 'Licenses'
    licenses.mkdir()
    for name, (url, expected) in LICENSES.items():
        shutil.copy2(fetch(url, CACHE / 'licenses' / name, expected), licenses / name)
    shutil.copy2(ROOT / 'LICENSE', licenses / 'Galeforce-GPL-3.0.txt')
    shutil.copy2(ROOT / 'NOTICE.md', licenses / 'NOTICE.md')
    shutil.copy2(ROOT / 'lib/DolRecomp/LICENSE', licenses / 'DolRecomp-GPL-3.0.txt')
    shutil.copy2(CHASSIS / 'COPYING', licenses / 'RecompCore-Dolphin-COPYING.txt')
    (resources / 'recomp/build-id.txt').write_text(build_id(resources) + '\n')


LAUNCH_SCRIPT = '''#!/bin/sh
set -eu
galeforce_contents="$(CDPATH= cd "$(dirname "$0")/.." && pwd)"
galeforce_resources="$galeforce_contents/Resources"
galeforce_user_dir="$HOME/Library/Application Support/Pokemon XD Recomp"
mkdir -p "$galeforce_user_dir/GameSettings" "$galeforce_user_dir/Logs"
if [ ! -f "$galeforce_user_dir/config.ini" ]; then
    cp "$galeforce_resources/Defaults/config.ini" "$galeforce_user_dir/config.ini"
fi
if [ ! -f "$galeforce_user_dir/GameSettings/GXXE01.ini" ]; then
    cp "$galeforce_resources/Defaults/GXXE01.ini" "$galeforce_user_dir/GameSettings/GXXE01.ini"
fi
exec "$galeforce_contents/MacOS/xd-settings" \\
    --runner "$galeforce_contents/MacOS/moderngekko-run" \\
    --resources "$galeforce_resources" \\
    --user-dir "$galeforce_user_dir" "$@" >> "$galeforce_user_dir/Logs/settings.log" 2>&1
'''


def package_mac(stage, key):
    app = stage / 'Galeforce.app'
    contents = app / 'Contents'
    executables = contents / 'MacOS'
    executables.mkdir(parents=True)
    for name in ('moderngekko-run', 'xd-settings', 'xd-camera.dylib'):
        shutil.copy2(require(RUNTIME_BUILD / name), executables / name)
    try:
        check_version(executables / 'xd-settings', VERSION)
    except RuntimeError as error:
        raise SystemExit(f'{error}; rebuild with ./xd runtime.')
    stage_resources(contents / 'Resources', key)
    (executables / 'launch.sh').write_text(LAUNCH_SCRIPT)
    (executables / 'launch.sh').chmod(0o755)
    subprocess.run(['xcrun', 'clang', '-Os', '-mmacosx-version-min=11.0', str(ROOT / 'scripts/mac_launcher.c'),
                    '-o', str(executables / 'Galeforce')], check=True)
    with (contents / 'Info.plist').open('wb') as output:
        plistlib.dump({
            'CFBundleIdentifier': 'io.github.donovanmontoya.galeforce',
            'CFBundleName': 'Galeforce', 'CFBundleDisplayName': 'Galeforce',
            'CFBundleExecutable': 'Galeforce', 'CFBundlePackageType': 'APPL',
            'CFBundleShortVersionString': VERSION, 'CFBundleVersion': VERSION,
            'LSMinimumSystemVersion': '11.0', 'NSHighResolutionCapable': True,
            'LSArchitecturePriority': ['arm64'],
        }, output)
    audit(stage)
    # Ad-hoc signature: the app is not notarized, so first launch needs Open from the context menu.
    subprocess.run(['codesign', '--force', '--deep', '--sign', '-', str(app)], check=True)
    (stage / 'Applications').symlink_to('/Applications')
    image = OUTPUT / f'Galeforce-{VERSION}-macOS-arm64.dmg'
    image.unlink(missing_ok=True)
    subprocess.run(['hdiutil', 'create', '-volname', 'Galeforce', '-srcfolder', str(stage), '-ov',
                    '-format', 'ULMO', str(image)], check=True)
    return app, image


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.parse_args()
    key = platform_key()
    stage = OUTPUT / 'stage'
    if stage.exists():
        shutil.rmtree(stage)
    stage.mkdir(parents=True)
    app, image = package_mac(stage, key)
    print(f'{app}\n{image} ({image.stat().st_size // (1024 * 1024)} MiB, key {key})')


if __name__ == '__main__':
    main()
