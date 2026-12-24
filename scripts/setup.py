#!/usr/bin/env python3
"""One-step setup for the native port, on Windows, Mac and Linux.

Extracts your disc image, fetches the build tools and sources, and builds the game,
its renderer and the launcher on this computer. It downloads build tools, never game
data. The launcher runs it with --app and shows its progress (frontend/setup_client.hpp).
The browser page is for a source clone that has no launcher yet.

    python3 scripts/setup.py                  the page, in your browser
    python3 scripts/setup.py --disc PATH      the same steps in the terminal
    python3 scripts/setup.py --older          the older recompiled version (Mac, Linux)
"""
import argparse
import contextlib
import hashlib
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import os
from pathlib import Path
import platform
import re
import secrets
import shutil
import signal
import subprocess
import sys
import threading
import time
from urllib.parse import unquote, urlsplit
from urllib.request import urlopen
import uuid
import webbrowser

import port_toolchain
from xd import DOL_SHA1, verify_game

ROOT = Path(__file__).resolve().parents[1]
DTK_VERSION = 'v1.8.4'
DTK_HASHES = {
    'dtk-macos-arm64': '5ba1fd76adf937847277a1ebe2238b698df0020c3dbbde23ecb126f00fb10353',
    'dtk-macos-x86_64': '84bcab745a070bb970cf4bc0d69ddce9f6a58d5de257999ccc8adfa1567d17c9',
    'dtk-linux-x86_64': '7c86b1994401bde0cad1d308e6c04cccb65e85453ccc5062ac12baab3b03d320',
    'dtk-linux-aarch64': '889a551d57916772f21a29c997579e0508f268c96bcbc946a0a66bff029cf97c',
    'dtk-windows-x86_64.exe': '6a693e95aa4d30acccc673343302a4abdfa3146bd0fb15cb1a2bce924cbc782a',
}
ANTIVIRUS = ('Your antivirus blocked a program this setup had just built, so the build could not go on. Programs built on '
             'your own computer are unknown to it, and it sometimes guesses wrong. Its history (Windows Security › Virus & '
             'threat protection › Protection history) names the file. Setup changes no antivirus settings. Starting again '
             'builds the file afresh.')
MAX_DISC = 5 * 1024**3
GIB = 1024**3
BUILD_TOOLS = ('cmake==4.4.4', 'ninja==1.13.0')
STOPPED = 'Setup stopped. Your disc, saves, and completed build files were kept. Start again to resume.'
# The page's server ends by itself once nothing has used it for this long.
IDLE_SECONDS = 15 * 60
# The exit code of --app when another setup already holds the lock.
RUNNING = 3
# Headers SDL needs to open a window and play sound on Linux, and who packages them.
LINUX_HEADERS = ('X11/Xlib.h', 'X11/extensions/Xext.h', 'X11/extensions/Xrandr.h', 'X11/Xcursor/Xcursor.h',
                 'X11/extensions/Xfixes.h', 'X11/extensions/XInput2.h', 'X11/extensions/scrnsaver.h',
                 'X11/extensions/XTest.h', 'xkbcommon/xkbcommon.h', 'wayland-client.h', 'EGL/egl.h', 'libudev.h')
LINUX_INSTALL = (
    ('apt-get', 'sudo apt install build-essential clang-18 llvm-18-dev git pkg-config python3-venv libx11-dev libxext-dev libxrandr-dev '
                'libxcursor-dev libxfixes-dev libxi-dev libxss-dev libxtst-dev libxkbcommon-dev libwayland-dev '
                'libdecor-0-dev libegl-dev libgl-dev libasound2-dev libpulse-dev libpipewire-0.3-dev libudev-dev '
                'libdbus-1-dev'),
    ('dnf', 'sudo dnf install gcc-c++ clang18 llvm18-devel git pkgconf libX11-devel libXext-devel libXrandr-devel libXcursor-devel '
            'libXfixes-devel libXi-devel libXScrnSaver-devel libXtst-devel libxkbcommon-devel wayland-devel '
            'libdecor-devel mesa-libEGL-devel mesa-libGL-devel alsa-lib-devel pulseaudio-libs-devel pipewire-devel '
            'systemd-devel dbus-devel'),
    ('pacman', 'sudo pacman -S --needed base-devel git libx11 libxext libxrandr libxcursor libxfixes libxi '
               'libxss libxtst libxkbcommon wayland libdecor libglvnd alsa-lib libpulse pipewire systemd-libs dbus'),
)
WINDOWS_PATH_LIMIT = 95
WINGET = ('winget', 'install', '--exact', '--accept-source-agreements', '--accept-package-agreements', '--id')
WINDOWS_COMPILER = (*WINGET, 'Microsoft.VisualStudio.2022.BuildTools', '--override',
                    '--passive --wait --norestart --add Microsoft.VisualStudio.Workload.VCTools --includeRecommended')


def dtk_asset(system=None, machine=None):
    system = system or sys.platform
    machine = (machine or platform.machine()).lower()
    x86, arm = machine in ('x86_64', 'amd64'), machine in ('arm64', 'aarch64')
    if system == 'darwin':
        name = f"dtk-macos-{'arm64' if arm else 'x86_64' if x86 else ''}"
    elif system == 'win32':
        name = f"dtk-windows-{'x86_64' if x86 else ''}.exe"
    else:
        name = f"dtk-linux-{'aarch64' if arm else 'x86_64' if x86 else ''}"
    if system not in ('darwin', 'linux', 'win32') or name not in DTK_HASHES:
        raise RuntimeError('Game setup supports 64-bit Windows, macOS and Linux.')
    return name


def digest(path):
    with path.open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def need(text, command=None, install=None):
    """Something missing: what to do, the command that does it, and whether the page can run it."""
    return {'text': text, 'command': subprocess.list2cmdline(command) if isinstance(command, tuple) else command,
            'install': install}


class Setup:
    """Shared by both versions: the disc, downloads, commands and the page's state."""
    older = False
    steps = ()

    def __init__(self, root=ROOT):
        self.root = Path(root).resolve()
        self.lock = threading.RLock()
        self.cancel = threading.Event()
        self.busy = False
        self.phase = 'Welcome'
        self.step = 0          # 1-based step being done; 0 before the first
        self.progress = None   # 0-1 within the step, None when unknown
        self.error = ''
        self.lines = []
        self.disc = None
        self.process = None
        self.checked = None    # cached prerequisites
        self.last_used = time.monotonic()
        self.log = self.root / 'build/setup/setup.log'
        self.tools = self.root / '.cache/tools-venv' / ('Scripts' if os.name == 'nt' else 'bin')
        self.python = self.tools / ('python.exe' if os.name == 'nt' else 'python3')
        self.env = dict(os.environ)
        extra = [r'C:\Program Files\Git\cmd'] if os.name == 'nt' else ['/opt/homebrew/bin', '/usr/local/bin']
        self.env['PATH'] = os.pathsep.join([str(self.tools), *extra, self.env.get('PATH', '')])
        # Child Python processes print progress at once, in UTF-8 whatever the console uses.
        self.env.update(PYTHONUTF8='1', PYTHONUNBUFFERED='1')
        try:
            selected = self.root / json.loads((self.root / 'build/setup/disc.json').read_text())['path']
            if selected.resolve().is_relative_to(self.root / 'iso/setup-import') and selected.is_file():
                self.disc = selected
        except (OSError, ValueError, KeyError, TypeError):
            pass

    # What this version needs and does.
    def prepared(self):
        raise NotImplementedError

    def requirements(self):
        raise NotImplementedError

    def warnings(self):
        return []

    def build(self):
        raise NotImplementedError

    def launch_command(self):
        raise NotImplementedError

    def extracted(self):
        try:
            verify_game(self.root / 'extracted/GXXE01')
            return True
        except (RuntimeError, OSError):
            return False

    def which(self, tool):
        return shutil.which(tool, path=self.env['PATH'])

    def prerequisites(self):
        missing = []
        if sys.version_info < (3, 11):
            missing.append(need('Install Python 3.11 or newer, then reopen setup.'))
        try:
            dtk_asset()
        except RuntimeError as error:
            missing.append(need(str(error)))
        missing += self.requirements()
        if not (self.root / '.git').exists():
            missing.append(need('Use a Git clone of this project. The source ZIP does not contain the pinned dependencies.'))
        if (self.root / 'extracted/GXXE01').exists() and not self.extracted():
            missing.append(need('The existing extracted/GXXE01 directory does not pass verification. It was left '
                                'unchanged. Move it aside before importing a fresh disc.'))
        return missing

    def missing(self):
        # The page asks every second; the checks start compilers, so reuse them briefly.
        if self.checked is None or time.monotonic() - self.checked[0] > 5:
            self.checked = time.monotonic(), self.prerequisites()
        return self.checked[1]

    def state(self):
        self.last_used = time.monotonic()
        with self.lock:
            busy = self.busy
            result = dict(busy=busy, phase=self.phase, error=self.error, step=self.step, steps=list(self.steps),
                          progress=self.progress, lines=self.lines[-120:], disc=self.disc.name if self.disc else '',
                          platform=sys.platform, older=self.older)
        # Not under the lock: these read files and may start programs.
        result.update(extracted=self.extracted(), prepared=self.prepared(), missing=[] if busy else self.missing(),
                      warnings=self.warnings())
        return result

    def say(self, text):
        with self.lock:
            self.lines.append(str(text))
            self.lines = self.lines[-400:]
            self.log.parent.mkdir(parents=True, exist_ok=True)
            with self.log.open('a', encoding='utf-8') as output:
                output.write(str(text) + '\n')

    def stage(self, index):
        self.check_cancel()
        with self.lock:
            self.step, self.progress = index, None
            self.phase = self.steps[index - 1]
        self.say(f'\n{index} of {len(self.steps)} · {self.phase}')

    def check_cancel(self):
        if self.cancel.is_set():
            raise RuntimeError(STOPPED)

    def command(self, *args, env=None):
        self.check_cancel()
        self.say('$ ' + ' '.join(map(str, args)))
        group = (dict(creationflags=subprocess.CREATE_NEW_PROCESS_GROUP | subprocess.CREATE_NO_WINDOW) if os.name == 'nt'
                 else dict(start_new_session=True))
        env = env or self.env
        args = [str(a) for a in args]
        args[0] = shutil.which(args[0], path=env.get('PATH') or env.get('Path')) or args[0]
        with self.lock:
            self.check_cancel()
            self.process = subprocess.Popen(args, cwd=self.root, env=env, stdin=subprocess.DEVNULL,
                                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                            text=True, encoding='utf-8', errors='replace', **group)
            process = self.process
        blocked = False
        try:
            for line in process.stdout:
                blocked = blocked or 'WinError 225]' in line  # ERROR_VIRUS_INFECTED
                # Ninja and port_guest.py both number their work: "[12/345] ...".
                count = re.match(r'\[(\d+)/(\d+)\] ', line)
                if count:
                    with self.lock:
                        self.progress = int(count[1]) / max(1, int(count[2]))
                self.say(line.rstrip())
            code = process.wait()
            self.check_cancel()
            if code and blocked:
                raise RuntimeError(ANTIVIRUS)
            if code:
                raise RuntimeError('This step failed. The details below show why. Fix the reported problem, then '
                                   'start again; completed work is reused.')
        finally:
            process.stdout.close()
            with self.lock:
                self.process = None

    def stop(self):
        self.cancel.set()
        with self.lock:
            process = self.process
            if process and process.poll() is None:
                if os.name == 'nt':
                    subprocess.run(['taskkill', '/T', '/F', '/PID', str(process.pid)], capture_output=True)
                    return
                try:
                    os.killpg(process.pid, signal.SIGTERM)
                except ProcessLookupError:
                    pass

    def download(self, url, target, expected, size=0):
        """Fetches url to target; the file appears only when its SHA-256 matches."""
        target.parent.mkdir(parents=True, exist_ok=True)
        temporary = target.with_name(target.name + '.download')
        try:
            done, reported = 0, 0
            with urlopen(url, timeout=60) as source, temporary.open('wb') as output:
                while chunk := source.read(1024 * 1024):
                    self.check_cancel()
                    output.write(chunk)
                    done += len(chunk)
                    if size:
                        with self.lock:
                            self.progress = min(1, done / size)
                        if done * 10 // size > reported:
                            reported = done * 10 // size
                            self.say(f'Downloaded {done >> 20} of {size >> 20} MB')
            if digest(temporary) != expected:
                raise RuntimeError(f'The download of {target.name} failed its SHA-256 check. It was not used. Start again to retry.')
            temporary.replace(target)
        finally:
            temporary.unlink(missing_ok=True)
        return target

    def extraction_tool(self):
        name = dtk_asset()
        target = self.root / '.cache/setup-tools' / DTK_VERSION / name
        if target.is_file():
            if digest(target) != DTK_HASHES[name]:
                raise RuntimeError('The cached extraction tool failed verification. Move .cache/setup-tools aside and retry.')
        else:
            self.download(f'https://github.com/encounter/decomp-toolkit/releases/download/{DTK_VERSION}/{name}',
                          target, DTK_HASHES[name])
        target.chmod(0o755)
        return target

    def receive_disc(self, source, size, name):
        name = Path(name.replace('\\', '/')).name
        if Path(name).suffix.lower() not in ('.iso', '.rvz', '.gcm') or not 0 < size <= MAX_DISC:
            raise ValueError('Choose an ISO, RVZ, or GCM disc image up to 5 GiB.')
        with self.lock:
            if self.busy:
                raise ValueError('Wait for the current operation to finish.')
            self.busy = True
            self.phase = 'Copying your selected disc'
            self.error = ''
        folder = self.root / 'iso/setup-import' / uuid.uuid4().hex
        partial = folder / (name + '.upload')
        try:
            folder.mkdir(parents=True)
            remaining = size
            with partial.open('xb') as output:
                while remaining:
                    chunk = source.read(min(1024 * 1024, remaining))
                    if not chunk:
                        raise ValueError('Disc transfer was interrupted. Choose the file again.')
                    output.write(chunk)
                    remaining -= len(chunk)
            target = folder / name
            partial.rename(target)
            record = self.root / 'build/setup/disc.json'
            record.parent.mkdir(parents=True, exist_ok=True)
            record.write_text(json.dumps({'path': target.relative_to(self.root).as_posix()}))
            with self.lock:
                self.disc = target
                self.phase = 'Disc selected'
            return target
        finally:
            partial.unlink(missing_ok=True)
            with self.lock:
                self.busy = False

    def begin(self):
        """Checks that setup can run and marks it busy."""
        missing = self.prerequisites()
        with self.lock:
            if self.busy:
                raise ValueError('Setup is already running.')
            if missing:
                raise ValueError('\n'.join(m['text'] for m in missing))
            if not self.extracted() and not self.disc:
                raise ValueError('Choose your disc image first.')
            self.cancel.clear()
            self.busy = True
            self.error = ''
            self.phase = 'Starting'

    def start(self):
        self.begin()
        threading.Thread(target=self.work, daemon=True).start()

    def work(self):
        try:
            self.stage(1)
            self.extract()
            self.build()
            with self.lock:
                self.phase = 'Ready to play'
                self.step, self.progress = len(self.steps) + 1, None
            self.say('Finished. Setup checks that everything builds; it does not test gameplay.')
        except Exception as error:
            with self.lock:
                self.error = str(error)
                self.phase = 'Setup stopped'
            self.say(str(error))
        finally:
            with self.lock:
                self.busy = False
                self.checked = None

    def extract(self):
        if not self.extracted():
            tool = self.extraction_tool()
            partial = self.root / 'extracted/GXXE01.partial'
            if partial.exists():
                self.keep_partial(partial)
            try:
                self.command(sys.executable, self.root / 'scripts/xd.py', 'extract', '--disc', self.disc, '--dtk', tool)
            except BaseException:
                if partial.exists():
                    self.keep_partial(partial)
                raise
        verify_game(self.root / 'extracted/GXXE01')
        self.say('Verified original USA main.dol: ' + DOL_SHA1)

    def tools_ready(self):
        try:
            return self.python.is_file() and not subprocess.run([str(self.python), '-m', 'pip', '--version'], capture_output=True).returncode
        except OSError:
            return False

    def local_tools(self):
        if not self.tools_ready():
            # --clear: a setup stopped while making it leaves one without pip.
            self.command(sys.executable, '-m', 'venv', '--clear', self.tools.parent)
        self.command(self.python, '-m', 'pip', 'install', '--disable-pip-version-check', *BUILD_TOOLS)

    def keep_partial(self, partial):
        destination = self.root / 'build/setup' / ('incomplete-extraction-' + uuid.uuid4().hex)
        destination.parent.mkdir(parents=True, exist_ok=True)
        partial.rename(destination)
        self.say('Incomplete extraction preserved at ' + str(destination))

    def launch(self):
        with self.lock:
            if self.busy or not self.prepared():
                raise ValueError('Finish setup before opening the launcher.')
        self.log.parent.mkdir(parents=True, exist_ok=True)
        group = dict(creationflags=subprocess.CREATE_NEW_PROCESS_GROUP) if os.name == 'nt' else dict(start_new_session=True)
        with self.log.open('a') as output:
            subprocess.Popen(self.launch_command(), cwd=self.root, env=self.env, stdin=subprocess.DEVNULL,
                             stdout=output, stderr=subprocess.STDOUT, **group)


class NativeSetup(Setup):
    """The native port: Clang lowers the decomp to this computer's code (docs/native-port.md)."""
    steps = ('Extract and check your disc', 'Get the build tools', 'Get the source code', 'Build the game',
             'Build the renderer', 'Build the launcher')

    def __init__(self, root=ROOT):
        super().__init__(root)
        build = self.root / 'build'
        windows, mac = sys.platform == 'win32', sys.platform == 'darwin'
        self.port = build / 'port' / ('guest-win' if windows else 'guest')
        self.game = self.port / ('xd-native.exe' if windows else 'xd-native')
        self.bridge_build = build / 'port' / ('render-win' if windows else 'render')
        self.bridge = 'xdrender.dll' if windows else 'libxdrender.dylib' if mac else 'libxdrender.so'
        self.launcher_build = build / ('launcher-win' if windows else 'launcher-mac' if mac else 'launcher-linux')
        self.launcher = self.launcher_build / ('Galeforce.exe' if windows else 'Galeforce')
        self.app = build / 'native-mac/Pokemon XD Native.app'

    def prepared(self):
        return (self.extracted() and self.game.is_file() and (self.port / self.bridge).is_file()
                and (self.app.is_dir() if sys.platform == 'darwin' else self.launcher.is_file()))

    def requirements(self):
        missing = []
        if sys.platform == 'win32':
            # The compiler stops at 260 characters, and the build adds up to 155 to this folder's path.
            if len(str(self.root)) > WINDOWS_PATH_LIMIT:
                missing.append(need(f'This folder’s path is too long for Windows build tools ({len(str(self.root))} characters; the '
                                    f'limit is {WINDOWS_PATH_LIMIT}). Move the folder somewhere shorter, such as C:\\Galeforce, '
                                    'and open setup there.'))
            if not self.which('git'):
                missing.append(need('Git is not installed.', (*WINGET, 'Git.Git'), 'git'))
            if not port_toolchain.windows():
                missing.append(need('Microsoft’s C++ build tools are not installed (Visual Studio Build Tools, “Desktop '
                                    'development with C++”, about 7 GB).', WINDOWS_COMPILER, 'compiler'))
        elif sys.platform == 'darwin':
            if subprocess.run(['xcode-select', '-p'], capture_output=True).returncode:
                missing.append(need('Apple’s Command Line Tools are not installed. They include Git and the compiler.',
                                    ('xcode-select', '--install'), 'compiler'))
        else:
            absent = [t for t in ('git', 'g++', 'pkg-config') if not self.which(t)]
            if any(not (Path('/usr/include') / h).exists() and not (Path('/usr/local/include') / h).exists() for h in LINUX_HEADERS):
                absent.append('window and input libraries')
            command = next((c for tool, c in LINUX_INSTALL if shutil.which(tool)), None)
            try:
                import ensurepip  # noqa: F401  Debian and Ubuntu package it separately (python3-venv)
            except ImportError:
                absent.append('Python venv')
            if not port_toolchain.llvm(self.root):
                absent.append('LLVM and Clang 18')
            if absent:
                missing.append(need('Some packages are missing: ' + ', '.join(absent) + '. Run the '
                                    'command in a terminal, or install your distribution’s equivalents.', command))
        if sys.platform in ('win32', 'darwin') and not port_toolchain.llvm_package() and not port_toolchain.llvm(self.root):
            missing.append(need('Install LLVM and Clang 18 with development files. There is no ready-made package for this computer.'))
        space = shutil.disk_usage(self.root).free
        wanted = 3 if self.prepared() else 14
        if space < wanted * GIB:
            missing.append(need(f'Setup needs about {wanted} GB of free space on this drive; {space / GIB:.0f} GB is free.'))
        return missing

    def warnings(self):
        if sys.platform == 'win32':
            import winreg
            try:
                with winreg.OpenKey(winreg.HKEY_LOCAL_MACHINE, r'SYSTEM\CurrentControlSet\Control\CI\Policy') as key:
                    if winreg.QueryValueEx(key, 'VerifiedAndReputablePolicyState')[0] == 1:
                        return ['Smart App Control is on. It can block the game after setup, because programs built on your '
                                'own computer aren’t signed. Windows Security › App & browser control shows its setting.']
            except OSError:
                pass
        return []

    def install(self, what):
        """Runs the installer for a missing Windows or Mac prerequisite; Windows asks for permission."""
        commands = {('win32', 'git'): (*WINGET, 'Git.Git'), ('win32', 'compiler'): WINDOWS_COMPILER,
                    ('darwin', 'compiler'): ('xcode-select', '--install')}
        command = commands.get((sys.platform, what))
        if not command:
            raise ValueError('Install that by hand, then return here.')
        with self.lock:
            if self.busy:
                raise ValueError('Wait for the current operation to finish.')
            self.cancel.clear()
            self.busy, self.error, self.step, self.progress = True, '', 0, None
            self.phase = 'Installing. Allow it if your computer asks for permission'

        def run():
            try:
                self.command(*command)
                with self.lock:
                    self.phase = ('Finish the installer window that opened, then return here' if sys.platform == 'darwin'
                                  else 'Installed')
            except Exception as error:
                with self.lock:
                    self.error, self.phase = str(error), 'The installer did not finish'
            finally:
                with self.lock:
                    self.busy, self.checked = False, None
        thread = threading.Thread(target=run, daemon=True)
        thread.start()
        return thread

    def compiler(self):
        prefix = port_toolchain.llvm(self.root)
        if prefix:
            self.say(f'Using LLVM 18 from {prefix}')
            return prefix
        name, size, expected = port_toolchain.llvm_package()
        target = port_toolchain.private_llvm(self.root)
        archive = target.parent / name
        if not archive.is_file() or archive.stat().st_size != size or digest(archive) != expected:
            self.say(f'Downloading {name} ({size >> 20} MB) from the LLVM project')
            self.download(port_toolchain.LLVM_URL + name.replace('+', '%2B'), archive, expected, size)
        self.say('Unpacking LLVM 18')
        with self.lock:
            self.progress = None
        port_toolchain.unpack_llvm(archive, target, self.check_cancel)
        if not port_toolchain.usable_llvm(target):
            raise RuntimeError('The downloaded LLVM 18 does not run on this computer. Install LLVM and Clang 18 with '
                               'development files from your system’s packages, then start again.')
        archive.unlink()
        return target

    def fingerprint(self):
        """Identifies the inputs of the game link, so an unchanged game is not rebuilt."""
        total = hashlib.sha256()
        files = [p for d in ('port/src', 'port/include', 'port/patches', 'port/tools/xdlower') for p in (self.root / d).rglob('*')]
        files += [self.root / 'port/hooks.txt', *(self.root / 'scripts').glob('port_*.py')]
        for path in sorted(p for p in files if p.is_file() and p.suffix != '.pyc'):
            total.update(path.relative_to(self.root).as_posix().encode() + b'\0' + path.read_bytes())
        head = subprocess.run(['git', '-C', str(self.root / 'lib/xd-decomp'), 'rev-parse', 'HEAD'], env=self.env,
                              capture_output=True, text=True).stdout
        return hashlib.sha256((total.hexdigest() + head).encode()).hexdigest()

    def cmake(self, source, build, target, env):
        if not (build / 'build.ninja').is_file():
            compilers = ('-DCMAKE_C_COMPILER=cl', '-DCMAKE_CXX_COMPILER=cl') if sys.platform == 'win32' else ()
            self.command('cmake', '-S', source, '-B', build, '-G', 'Ninja', '-DCMAKE_BUILD_TYPE=Release', *compilers, env=env)
        self.command('cmake', '--build', build, '--target', target, env=env)

    def build(self):
        self.stage(2)
        self.local_tools()
        env = self.env
        if sys.platform == 'win32':
            env = port_toolchain.windows_environment(port_toolchain.windows()[2])
            path = next((v for k, v in env.items() if k.upper() == 'PATH'), '')
            env = {k: v for k, v in env.items() if k.upper() != 'PATH'}
            env.update(PATH=os.pathsep.join([str(self.tools), path, self.env['PATH']]), PYTHONUTF8='1', PYTHONUNBUFFERED='1')
        self.compiler()

        self.stage(3)
        self.command('git', 'submodule', 'update', '--init', '--checkout', '--progress', 'lib/aurora', 'lib/xd-decomp')
        self.command('git', '-C', 'lib/xd-decomp', 'submodule', 'update', '--init', '--progress', 'extern/musyx')

        self.stage(4)
        stamp, wanted = self.port / 'setup.stamp', self.fingerprint()
        if self.game.is_file() and stamp.is_file() and stamp.read_text() == wanted:
            self.say('The game is up to date.')
        else:
            stamp.unlink(missing_ok=True)
            self.command(sys.executable, self.root / 'scripts/port_guest.py', 'link', '--progress', '--out', self.port)
            stamp.write_text(wanted)

        self.stage(5)
        self.cmake(self.root / 'port/render', self.bridge_build, 'xdrender', env)
        shutil.copy2(self.bridge_build / self.bridge, self.port / self.bridge)
        if sys.platform == 'win32':
            # The libraries the renderer loads: SDL, Dawn, the shader compiler, zlib and libpng.
            for library in sorted((self.bridge_build / '_deps').rglob('*.dll')):
                shutil.copy2(library, self.port / library.name)

        self.stage(6)
        with self.replaceable(self.launcher):
            self.cmake(self.root / 'frontend/launcher', self.launcher_build, 'galeforce', env)
        if sys.platform == 'darwin':
            self.command(sys.executable, self.root / 'scripts/package_native_mac.py')
        self.refresh_download()
        if not self.prepared():
            raise RuntimeError('Setup finished its steps but part of the game is missing. Send build/setup/setup.log with a bug report.')
        self.drop_imported_disc()

    def refresh_download(self):
        """Puts the launcher just built in place of the one a download came with, so an update reaches it."""
        app = self.root / 'Galeforce.app/Contents'
        target = app / 'MacOS/Galeforce' if sys.platform == 'darwin' else self.root / self.launcher.name
        # The installed copy differs from the build once it is signed, so remember both.
        installed = self.log.parent / 'launcher-installed.txt'
        built = digest(self.launcher)
        if not target.is_file() or digest(target) == built:
            return
        if installed.is_file() and installed.read_text().split() == [built, digest(target)]:
            return
        with self.replaceable(target):
            temporary = target.with_name(target.name + '.new')
            shutil.copy2(self.launcher, temporary)
            temporary.replace(target)
        shutil.copytree(self.launcher_build / 'Sys', (app / 'Resources' if sys.platform == 'darwin' else self.root) / 'Sys',
                        dirs_exist_ok=True)
        if sys.platform == 'darwin':
            self.command('codesign', '--force', '--deep', '--sign', '-', self.root / 'Galeforce.app')
        installed.parent.mkdir(parents=True, exist_ok=True)
        installed.write_text(f'{built} {digest(target)}\n')
        self.say('Updated the launcher in the project folder.')

    @contextlib.contextmanager
    def replaceable(self, program):
        """Lets the build replace a program that is running, as the launcher is while it shows setup.

        Windows locks a running program's file but allows renaming it."""
        aside = program.with_name(program.stem + '.previous' + program.suffix)
        if sys.platform != 'win32' or not program.is_file():
            yield
            return
        try:
            aside.unlink(missing_ok=True)
        except OSError:  # An earlier version is still open.
            aside = program.with_name(f'{program.stem}.previous-{uuid.uuid4().hex[:8]}{program.suffix}')
        moved = False
        try:
            with program.open('r+b'):
                pass
        except PermissionError:
            program.rename(aside)
            shutil.copy2(aside, program)  # An unchanged launcher needs no relink.
            moved = True
        yield
        if moved:
            self.say('Reopen Galeforce to use the launcher this setup built.')

    def drop_imported_disc(self):
        # The page's upload is this project's own copy; the extraction replaces it.
        imports = self.root / 'iso/setup-import'
        if self.disc and self.disc.is_relative_to(imports):
            shutil.rmtree(self.disc.parent, ignore_errors=True)
            (self.root / 'build/setup/disc.json').unlink(missing_ok=True)
            with self.lock:
                self.disc = None
            self.say('Removed the temporary copy of the disc image. Your original file is unchanged.')

    def launch_command(self):
        if sys.platform == 'darwin':
            return ['open', str(self.app)]
        return [str(self.launcher)]

    def shortcut(self):
        """Puts a shortcut to the launcher on the desktop."""
        if not self.prepared():
            raise ValueError('Finish setup first.')
        if sys.platform == 'win32':
            script = ('$s=(New-Object -ComObject WScript.Shell); $l=$s.CreateShortcut([IO.Path]::Combine('
                      '$s.SpecialFolders("Desktop"),"Pokemon XD Native.lnk")); $l.TargetPath=$env:XD_LAUNCHER; '
                      '$l.WorkingDirectory=$env:XD_ROOT; $l.Save()')
            result = subprocess.run(['powershell.exe', '-NoProfile', '-NonInteractive', '-Command', script], capture_output=True,
                                    env={**self.env, 'XD_LAUNCHER': str(self.launcher), 'XD_ROOT': str(self.root)})
            if result.returncode:
                raise ValueError('Windows did not create the shortcut.')
            return
        name = 'Pokemon XD Native'
        if sys.platform == 'darwin':
            link = Path.home() / 'Desktop' / f'{name}.app'
            if link.is_symlink():
                link.unlink()
            if link.exists():
                raise ValueError(f'{link} already exists and was left unchanged.')
            link.symlink_to(self.app)
            return
        applications = Path(os.environ.get('XDG_DATA_HOME') or Path.home() / '.local/share') / 'applications'
        applications.mkdir(parents=True, exist_ok=True)
        path = str(self.launcher).replace('\\', '\\\\').replace('"', '\\"').replace('`', '\\`').replace('$', '\\$')
        (applications / 'pokemon-xd-native.desktop').write_text(
            f'[Desktop Entry]\nType=Application\nName={name}\nExec="{path}"\nPath={self.root}\nCategories=Game;\n')


class OlderSetup(Setup):
    """The older recompiled version (scripts/xd.py): Mac and Linux only."""
    older = True
    steps = ('Extract and check your disc', 'Get the build tools', 'Check the compiler', 'Get the source code',
             'Build the game and settings', 'Finish setup')

    def prepared(self):
        ext = '.dylib' if sys.platform == 'darwin' else '.so'
        return self.extracted() and all((self.root / path).is_file() for path in (
            'lib/ModernGekko/build/moderngekko-run', 'lib/ModernGekko/build/xd-settings',
            f'lib/ModernGekko/build/xd-camera{ext}', f'build/module/gGXXE01_recomp{ext}'))

    def requirements(self):
        missing = []
        if sys.platform not in ('darwin', 'linux'):
            return [need('The older version can be set up on Mac and Linux only.')]
        for tool, advice in (
            ('git', 'Install Git, then reopen setup.'),
            ('cc', 'Install Xcode Command Line Tools on Mac (xcode-select --install), or a C compiler on Linux.'),
            ('c++', 'Install a C++23 compiler: Xcode Command Line Tools on Mac, GCC 13 or newer on Linux.'),
            ('pkg-config', 'Install pkg-config (brew install pkg-config on Mac; pkg-config on Linux).'),
        ):
            if not self.which(tool):
                missing.append(need(advice))
        return missing

    def build(self):
        self.stage(2)
        self.local_tools()
        self.stage(3)
        self.command('cmake', '-S', self.root / 'scripts/compiler-check', '-B', self.root / 'build/setup/compiler', '-G', 'Ninja')
        self.command('cmake', '--build', self.root / 'build/setup/compiler')
        self.stage(4)
        self.command('git', 'submodule', 'update', '--init', '--recursive', '--jobs', '2')
        self.stage(5)
        # Existing Ninja/module/translation caches are reused by the normal entrypoint.
        self.command(sys.executable, self.root / 'scripts/xd.py', '--jobs', '4', 'build')
        self.command(sys.executable, self.root / 'scripts/xd.py', 'probe')
        self.stage(6)
        if sys.platform == 'darwin':
            self.command(sys.executable, self.root / 'scripts/install_mac.py', '--project', self.root)

    def launch_command(self):
        app = self.root / 'build/mac/Pokemon XD.app'
        if sys.platform == 'darwin' and app.is_dir():
            return ['open', str(app)]
        return [sys.executable, str(self.root / 'scripts/xd.py'), 'settings']


def handler(setup, token):
    class Handler(BaseHTTPRequestHandler):
        def log_message(self, *args):
            pass

        def route(self):
            port = self.server.server_address[1]
            host = self.headers.get('Host', '')
            origin = self.headers.get('Origin')
            allowed = (f'127.0.0.1:{port}', f'localhost:{port}')
            if host not in allowed or (origin and origin not in tuple('http://' + h for h in allowed)):
                return None
            path = urlsplit(self.path).path
            prefix = '/' + token + '/'
            return path[len(prefix):] if path.startswith(prefix) else None

        def reply(self, value, code=200, kind='application/json'):
            data = value if isinstance(value, bytes) else json.dumps(value).encode()
            self.send_response(code)
            self.send_header('Content-Type', kind)
            self.send_header('Content-Length', str(len(data)))
            self.send_header('Cache-Control', 'no-store')
            self.send_header('X-Content-Type-Options', 'nosniff')
            self.send_header('Referrer-Policy', 'no-referrer')
            self.end_headers()
            self.wfile.write(data)

        def do_GET(self):
            route = self.route()
            if route == '':
                self.reply((ROOT / 'scripts/setup.html').read_bytes(), kind='text/html; charset=utf-8')
            elif route == 'state':
                self.reply(setup.state())
            else:
                self.reply({'error': 'Not found'}, 404)

        def do_POST(self):
            route = self.route()
            setup.last_used = time.monotonic()
            actions = {name: getattr(setup, name) for name in ('start', 'stop', 'launch', 'shortcut') if hasattr(setup, name)}
            if hasattr(setup, 'install'):
                actions.update({'install-git': lambda: setup.install('git'), 'install-compiler': lambda: setup.install('compiler')})
            try:
                if route == 'disc':
                    self.connection.settimeout(60)
                    length = int(self.headers.get('Content-Length', '0'))
                    setup.receive_disc(self.rfile, length, unquote(self.headers.get('X-Disc-Name', '')))
                elif route in actions:
                    actions[route]()
                else:
                    self.reply({'error': 'Not found'}, 404)
                    return
                self.reply({'ok': True})
            except (ValueError, OSError) as error:
                self.reply({'error': str(error)}, 400)
    return Handler


def exclusive(path):
    """Opens and locks path for this process, or returns None when another setup holds it."""
    path.parent.mkdir(parents=True, exist_ok=True)
    stream = path.open('a')
    try:
        if os.name == 'nt':
            import msvcrt
            stream.seek(0)
            msvcrt.locking(stream.fileno(), msvcrt.LK_NBLCK, 1)
        else:
            import fcntl
            fcntl.flock(stream, fcntl.LOCK_EX | fcntl.LOCK_NB)
    except OSError:
        stream.close()
        return None
    return stream


def choose(setup, disc):
    """Uses the player's own disc image in place: nothing is copied."""
    disc = Path(disc).expanduser().resolve()
    if not disc.is_file() or disc.suffix.lower() not in ('.iso', '.rvz', '.gcm'):
        raise ValueError('Choose an existing ISO, RVZ, or GCM disc image.')
    setup.disc = disc


def app_state(setup, running, full):
    """The state the launcher draws, one "key=value" a line; repeated keys are lists."""
    def clean(text):
        # The launcher's font has no curly double quotes or angle marks.
        text = str(text).translate({0x201C: '"', 0x201D: '"', 0x203A: '>', 0x00B7: '-'})
        return text.replace('\\', '\\\\').replace('\r', '').replace('\n', '\\n').replace('\t', '\\t')
    with setup.lock:
        rows = [('running', int(running)), ('step', setup.step), ('phase', setup.phase), ('error', setup.error),
                ('progress', -1 if setup.progress is None else f'{setup.progress:.4f}')]
        rows += [('name', name) for name in setup.steps] + [('line', line) for line in setup.lines[-200:]]
    if full:  # Reads files and starts compilers, so only while nothing is being built.
        rows += [('checked', 1), ('extracted', int(setup.extracted())), ('prepared', int(setup.prepared()))]
        rows += [('warning', text) for text in setup.warnings()]
        rows += [('missing', (m['text'], m['command'] or '', m['install'] or '')) for m in setup.prerequisites()]
    return ''.join(key + '=' + ('\t'.join(map(clean, value)) if isinstance(value, tuple) else clean(value)) + '\n'
                   for key, value in rows)


def in_app(setup, folder, action, disc=None):
    """Runs one action for the launcher, which reads folder/state.txt and may create folder/cancel."""
    folder.mkdir(parents=True, exist_ok=True)
    state, cancel = folder / 'state.txt', folder / 'cancel'
    cancel.unlink(missing_ok=True)

    def write(text, attempts):
        temporary = folder / 'state.txt.new'
        temporary.write_text(text, encoding='utf-8', newline='\n')
        for attempt in range(attempts):
            try:
                temporary.replace(state)
                return True
            except PermissionError:  # Windows: the launcher is reading it.
                time.sleep(0.02)
        return False

    def job():
        try:
            if action == 'start':
                if disc:
                    choose(setup, disc)
                setup.begin()
                setup.work()
            elif action.startswith('install-'):
                setup.install(action.removeprefix('install-')).join()
            elif action == 'shortcut':
                setup.shortcut()
                setup.phase = 'Shortcut added'
        except (ValueError, OSError) as error:
            setup.error = str(error)

    worker = threading.Thread(target=job, daemon=True)
    worker.start()
    last = None
    while worker.is_alive():
        if cancel.exists() and not setup.cancel.is_set():
            setup.stop()
        text = app_state(setup, True, False)
        if text != last and write(text, 1):
            last = text
        worker.join(0.25)
    cancel.unlink(missing_ok=True)
    write(app_state(setup, False, True), 200)
    return 1 if setup.error else 0


def in_terminal(setup, disc):
    """The whole setup without a browser. Returns the exit code."""
    say = setup.say

    def echo(text):
        say(text)
        print(text, flush=True)
    setup.say = echo
    if disc:
        try:
            choose(setup, disc)
        except ValueError as error:
            print(error, file=sys.stderr)
            return 2
    for warning in setup.warnings():
        print(warning)
    try:
        setup.begin()
    except ValueError as error:
        print(error, file=sys.stderr)
        for item in setup.prerequisites():
            if item['command']:
                print('  ' + item['command'], file=sys.stderr)
        return 2
    try:
        setup.work()
    except KeyboardInterrupt:
        setup.stop()
        return 1
    if setup.error:
        return 1
    print('\nOpen the launcher with:', subprocess.list2cmdline(setup.launch_command()))
    return 0


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--older', action='store_true', help='set up the older recompiled version')
    parser.add_argument('--disc', type=Path, help='your disc image: run in the terminal, without the page')
    parser.add_argument('--terminal', action='store_true', help='run in the terminal with the disc already extracted')
    parser.add_argument('--no-browser', action='store_true', help='print the page address instead of opening it')
    parser.add_argument('--app', type=Path, metavar='DIR', help='for the launcher: exchange state through files in DIR')
    parser.add_argument('--action', default='check', help='with --app',
                        choices=('check', 'start', 'install-git', 'install-compiler', 'shortcut'))
    args = parser.parse_args()
    if sys.version_info < (3, 11):
        parser.error('Install Python 3.11 or newer, then reopen setup.')
    if sys.platform not in ('darwin', 'linux', 'win32'):
        parser.error('Setup supports Windows, macOS and Linux.')
    for stream in (sys.stdout, sys.stderr):
        if stream:
            stream.reconfigure(errors='replace')  # a console code page may lack some characters
    # A process lock prevents two assistants from changing the same build tree.
    address = ROOT / '.cache/setup-address'
    lock = exclusive(ROOT / '.cache/setup.lock')
    if not lock:
        if args.app:
            return RUNNING
        url = address.read_text().strip() if address.is_file() else ''
        if url and not (args.disc or args.terminal):
            print('Setup is already open. Returning to its page:\n' + url)
            if not args.no_browser:
                webbrowser.open(url)
            return 0
        parser.error('Setup is already running for this checkout.')
    setup = (OlderSetup if args.older else NativeSetup)()
    if args.app:
        return in_app(setup, args.app, args.action, args.disc)
    if args.disc or args.terminal:
        return in_terminal(setup, args.disc)
    token = secrets.token_urlsafe(24)
    server = ThreadingHTTPServer(('127.0.0.1', 0), handler(setup, token))
    url = f'http://127.0.0.1:{server.server_port}/{token}/'
    address.touch(mode=0o600)
    address.write_text(url)

    def idle():
        while time.sleep(20) is None:
            if setup.busy:
                setup.last_used = time.monotonic()
            elif time.monotonic() - setup.last_used > IDLE_SECONDS:
                server.shutdown()
                return
    threading.Thread(target=idle, daemon=True).start()
    print('XD setup is running on this computer. Your disc stays here.\n' + url, flush=True)
    print('Keep this window open until setup finishes. Ctrl+C stops it.', flush=True)
    if not args.no_browser:
        webbrowser.open(url)
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        setup.stop()
    finally:
        address.unlink(missing_ok=True)
        server.server_close()
    return 0


if __name__ == '__main__':
    sys.exit(main())
