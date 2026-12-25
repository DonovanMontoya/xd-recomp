#!/usr/bin/env python3
"""Build the downloadable native-port launcher for this computer's platform.

The download is a project folder: the source at this commit, with its Git link so
setup can fetch the pinned dependencies and `git pull` can update it, and a prebuilt
Galeforce launcher at the top. It contains no game data and no game code; setup
builds the game from the player's own disc. Output: build/launcher-release.
"""
import argparse
import os
from pathlib import Path
import platform
import plistlib
import shutil
import stat
import subprocess
import sys
import tarfile
import tempfile
import time
import zipfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'scripts'))
import port_toolchain  # noqa: E402
from package_release import audit  # noqa: E402
from version import settings_version  # noqa: E402

VERSION = settings_version(ROOT)
OUTPUT = ROOT / 'build/launcher-release'
BUILD = OUTPUT / 'build'
REMOTE = 'https://github.com/DonovanMontoya/xd-recomp.git'
WINDOWS, MAC = sys.platform == 'win32', sys.platform == 'darwin'
KEY = 'windows-x86_64' if WINDOWS else 'macos-arm64' if MAC else 'linux-x86_64'
ADDED = ('Galeforce.exe', 'Galeforce.previous*.exe', 'Galeforce', 'Galeforce.app/', 'Sys/', 'Launcher licenses/', 'START HERE.txt')
START = {
    'windows-x86_64': '''1. Keep this folder together, somewhere with about 14 GB free and a short path,
   such as C:\\Galeforce.
2. Open Galeforce.exe. If Windows says it protected your PC, choose More info,
   then Run anyway. The launcher is not signed.
3. Choose your disc image. Galeforce builds the game and shows its progress.
''',
    'macos-arm64': '''1. Keep this folder together, somewhere with about 14 GB free.
2. macOS blocks downloaded apps that are not notarized. In Terminal, type
   xattr -dr com.apple.quarantine
   then a space, drag this folder onto the window and press Return.
3. Open Galeforce and choose your disc image. It builds the game and shows its progress.
''',
    'linux-x86_64': '''1. Keep this folder together, somewhere with about 14 GB free.
2. Run ./Galeforce and choose your disc image. It builds the game and shows its progress.
   If it does not start, run: sh 'Setup Linux.sh'
''',
}


def run(*args, **options):
    print('+', *args, flush=True)
    return subprocess.run([str(a) for a in args], check=True, **options)


def output(*args, **options):
    return run(*args, stdout=subprocess.PIPE, text=True, **options).stdout.strip()


def remove(path):
    def writable(function, name, _):
        os.chmod(name, stat.S_IWRITE)  # Git objects are read-only on Windows.
        function(name)
    if path.exists():
        shutil.rmtree(path, onerror=writable)


def environment():
    if WINDOWS:
        return port_toolchain.windows_environment(port_toolchain.windows()[2])
    return dict(os.environ)


def build(env):
    options = ['-DCMAKE_BUILD_TYPE=Release']
    if WINDOWS:
        # Static C++ runtime: a new PC does not have the Visual C++ redistributable.
        options += ['-DCMAKE_C_COMPILER=cl', '-DCMAKE_CXX_COMPILER=cl', '-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded']
    elif MAC:
        options += ['-DCMAKE_OSX_ARCHITECTURES=arm64', '-DCMAKE_OSX_DEPLOYMENT_TARGET=13.0']
    else:
        options += ['-DCMAKE_EXE_LINKER_FLAGS=-static-libstdc++ -static-libgcc']
    path = next((v for k, v in env.items() if k.upper() == 'PATH'), None)
    cmake, ctest = (shutil.which(tool, path=path) or tool for tool in ('cmake', 'ctest'))
    run(cmake, '-S', ROOT / 'frontend/launcher', '-B', BUILD, '-G', 'Ninja', *options, env=env)
    run(cmake, '--build', BUILD, env=env)
    run(ctest, '--test-dir', BUILD, '--output-on-failure', env=env)
    if WINDOWS:
        libraries = output('dumpbin', '/nologo', '/dependents', BUILD / 'Galeforce.exe', env=env, shell=True).lower()
        if 'vcruntime' in libraries or 'msvcp' in libraries:
            raise SystemExit('Galeforce.exe needs the Visual C++ redistributable:\n' + libraries)


def stage_source(folder):
    """A clean shallow clone of HEAD on main, never this checkout's own Git data."""
    run('git', 'init', '-q', '--template=', '-b', 'main', folder)
    git = ('git', '-C', folder)
    run(*git, 'config', 'core.logAllRefUpdates', 'false')
    run(*git, 'fetch', '-q', '--depth', '1', '--no-tags', ROOT.as_uri(), 'HEAD')
    # Files keep their .gitattributes line endings whatever this computer's setting is.
    run(*git, '-c', 'core.autocrlf=false', '-c', 'core.eol=lf', 'checkout', '-q', '-B', 'main', 'FETCH_HEAD')
    run(*git, 'remote', 'add', 'origin', REMOTE)
    run(*git, 'update-ref', 'refs/remotes/origin/main', 'HEAD')
    run(*git, 'config', 'branch.main.remote', 'origin')
    run(*git, 'config', 'branch.main.merge', 'refs/heads/main')
    run(*git, 'config', '--unset', 'core.logAllRefUpdates')
    (folder / '.git/FETCH_HEAD').unlink()
    # Git makes its objects read-only, and the xattr step for the Mac download then prints errors.
    for path in (folder / '.git/objects').rglob('*'):
        if path.is_file():
            path.chmod(0o644)
    (folder / '.git/info').mkdir(exist_ok=True)
    (folder / '.git/info/exclude').write_text(''.join(f'/{name}\n' for name in ADDED))


def stage_launcher(folder):
    if MAC:
        contents = folder / 'Galeforce.app/Contents'
        (contents / 'MacOS').mkdir(parents=True)
        shutil.copy2(BUILD / 'Galeforce', contents / 'MacOS/Galeforce')
        shutil.copytree(BUILD / 'Sys', contents / 'Resources/Sys')
        with (contents / 'Info.plist').open('wb') as file:
            plistlib.dump({'CFBundleIdentifier': 'io.github.donovanmontoya.galeforce-native', 'CFBundleName': 'Galeforce',
                           'CFBundleDisplayName': 'Galeforce', 'CFBundleExecutable': 'Galeforce',
                           'CFBundlePackageType': 'APPL', 'CFBundleShortVersionString': VERSION, 'CFBundleVersion': VERSION,
                           'NSHighResolutionCapable': True, 'LSMinimumSystemVersion': '13.0'}, file)
        run('codesign', '--force', '--deep', '--sign', '-', folder / 'Galeforce.app')
    else:
        name = 'Galeforce.exe' if WINDOWS else 'Galeforce'
        shutil.copy2(BUILD / name, folder / name)
        shutil.copytree(BUILD / 'Sys', folder / 'Sys')
    licenses = folder / 'Launcher licenses'
    licenses.mkdir()
    shutil.copy2(BUILD / '_deps/xd_sdl3-src/LICENSE.txt', licenses / 'SDL3.txt')
    shutil.copy2(BUILD / '_deps/xd_imgui-src/LICENSE.txt', licenses / 'Dear ImGui.txt')
    shutil.copy2(BUILD / 'Sys/Resources/XD_Fonts.txt', licenses / 'Fonts.txt')
    start = (f'Galeforce {VERSION}: the launcher for the Pokemon XD native port.\nEarly development: expect bugs.\n\n'
             f'You need your own USA disc image (.rvz, .iso or .gcm). No game data is included.\n\n{START[KEY]}\n'
             'Help: docs/getting-started.md. To update: git pull, then open setup again.\n')
    (folder / 'START HERE.txt').write_text(start, newline='\r\n' if WINDOWS else '\n')


def archive(folder):
    # A zip has no time zone. Unpacked west of where it was made, new files are dated in the
    # future, and ninja then runs CMake again and again instead of building.
    earlier = time.time() - 2 * 24 * 3600
    for path in folder.rglob('*'):
        os.utime(path, (earlier, earlier))
    if WINDOWS:
        target = OUTPUT / f'Galeforce-{VERSION}-{KEY}.zip'
        with zipfile.ZipFile(target, 'w', zipfile.ZIP_DEFLATED, compresslevel=9) as file:
            for path in sorted(folder.rglob('*')):
                file.write(path, path.relative_to(folder.parent))
        return target
    target = OUTPUT / f'Galeforce-{VERSION}-{KEY}.tar.gz'

    def anonymous(member):
        member.uid = member.gid = 0
        member.uname = member.gname = ''
        return member
    with tarfile.open(target, 'w:gz') as file:
        file.add(folder, folder.name, filter=anonymous)
    return target


def check(target):
    """Unpack the finished download elsewhere and use it as a player would."""
    base = Path(tempfile.mkdtemp())
    try:
        if WINDOWS:
            with zipfile.ZipFile(target) as file:
                if max(time.mktime((*entry.date_time, 0, 0, -1)) for entry in file.infolist()) > time.time() - 24 * 3600:
                    raise SystemExit('The download has files that would be dated in the future in another time zone.')
                file.extractall(base)
        else:
            run('tar', '-xzf', target, '-C', base)
        folder = base / f'Galeforce-{VERSION}'
        audit(folder)
        if output('git', '-C', folder, 'status', '--porcelain'):
            raise SystemExit('The packaged source has local changes.')
        if output('git', '-C', folder, 'rev-parse', 'HEAD') != output('git', '-C', ROOT, 'rev-parse', 'HEAD'):
            raise SystemExit('The packaged source is a different commit.')
        config = (folder / '.git/config').read_text()
        if 'extraheader' in config.lower() or str(ROOT) in config or config.count('url =') != 1:
            raise SystemExit('Unexpected Git configuration in the package:\n' + config)
        launcher = folder / ('Galeforce.app/Contents/MacOS/Galeforce' if MAC else 'Galeforce.exe' if WINDOWS else 'Galeforce')
        if output(launcher, '--version') != f'XD Settings {VERSION}':
            raise SystemExit('The packaged launcher reports a different version.')
        # First start with no --user-dir: it must find its own folder and draw the setup screen.
        picture = OUTPUT / f'first-start-{KEY}.bmp'
        picture.unlink(missing_ok=True)
        run(launcher, '--screenshot', picture, cwd=base, timeout=120,
            env={**os.environ, 'SDL_VIDEO_DRIVER': 'dummy', 'SDL_RENDER_DRIVER': 'software'})
        if not picture.is_file():
            raise SystemExit('The packaged launcher did not draw its first screen.')
    finally:
        remove(base)


def main():
    argparse.ArgumentParser(description=__doc__).parse_args()
    if platform.machine().lower() not in (('arm64',) if MAC else ('amd64', 'x86_64')):
        raise SystemExit('Launcher downloads are built for x86-64 Windows and Linux and Apple Silicon Macs.')
    if output('git', '-C', ROOT, 'status', '--porcelain', '--untracked-files=no', '--ignore-submodules=all'):
        raise SystemExit('Commit your changes first: the package contains the committed source.')
    OUTPUT.mkdir(parents=True, exist_ok=True)
    build(environment())
    stage = OUTPUT / 'stage'
    remove(stage)
    folder = stage / f'Galeforce-{VERSION}'
    folder.mkdir(parents=True)
    stage_source(folder)
    stage_launcher(folder)
    audit(folder)
    target = archive(folder)
    check(target)
    print(f'{target} ({target.stat().st_size / 1e6:.1f} MB)')


if __name__ == '__main__':
    main()
