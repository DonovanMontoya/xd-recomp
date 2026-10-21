#!/usr/bin/env python3
"""Local first-run assistant. Downloads build tools, never game data."""
import argparse
import hashlib
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import os
from pathlib import Path
import platform
import secrets
import shutil
import signal
import subprocess
import sys
import threading
from urllib.parse import unquote, urlsplit
from urllib.request import urlopen
import uuid
import webbrowser

from xd import DOL_SHA1, verify_game

ROOT = Path(__file__).resolve().parents[1]
DTK_VERSION = 'v1.8.4'
DTK_HASHES = {
    'dtk-macos-arm64': '5ba1fd76adf937847277a1ebe2238b698df0020c3dbbde23ecb126f00fb10353',
    'dtk-macos-x86_64': '84bcab745a070bb970cf4bc0d69ddce9f6a58d5de257999ccc8adfa1567d17c9',
    'dtk-linux-x86_64': '7c86b1994401bde0cad1d308e6c04cccb65e85453ccc5062ac12baab3b03d320',
    'dtk-linux-aarch64': '889a551d57916772f21a29c997579e0508f268c96bcbc946a0a66bff029cf97c',
}
MAX_DISC = 5 * 1024**3


def dtk_asset(system=None, machine=None):
    system = system or sys.platform
    machine = (machine or platform.machine()).lower()
    if system == 'darwin':
        arch = 'arm64' if machine in ('arm64', 'aarch64') else 'x86_64' if machine in ('x86_64', 'amd64') else ''
        name = f'dtk-macos-{arch}'
    else:
        arch = 'aarch64' if machine in ('arm64', 'aarch64') else 'x86_64' if machine in ('x86_64', 'amd64') else ''
        name = f'dtk-linux-{arch}'
    if system not in ('darwin', 'linux') or name not in DTK_HASHES:
        raise RuntimeError('Game setup supports 64-bit macOS and Linux. Native Windows setup is not available yet.')
    return name


def digest(path):
    with path.open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


class Setup:
    def __init__(self, root=ROOT):
        self.root = Path(root).resolve()
        self.lock = threading.RLock()
        self.cancel = threading.Event()
        self.busy = False
        self.phase = 'Welcome'
        self.error = ''
        self.lines = []
        self.disc = None
        self.process = None
        self.log = self.root / 'build/setup/setup.log'
        self.tools = self.root / '.cache/tools-venv/bin'
        self.env = dict(os.environ)
        self.env['PATH'] = os.pathsep.join([str(self.tools), '/opt/homebrew/bin', '/usr/local/bin', self.env.get('PATH', '')])
        try:
            selected = self.root / json.loads((self.root / 'build/setup/disc.json').read_text())['path']
            if selected.resolve().is_relative_to(self.root / 'iso/setup-import') and selected.is_file():
                self.disc = selected
        except (OSError, ValueError, KeyError, TypeError):
            pass

    def extracted(self):
        try:
            verify_game(self.root / 'extracted/GXXE01')
            return True
        except (RuntimeError, OSError):
            return False

    def prepared(self):
        ext = '.dylib' if sys.platform == 'darwin' else '.so'
        return self.extracted() and all((self.root / path).is_file() for path in (
            'lib/ModernGekko/build/moderngekko-run', 'lib/ModernGekko/build/xd-settings',
            f'lib/ModernGekko/build/xd-camera{ext}', f'build/module/gGXXE01_recomp{ext}'))

    def prerequisites(self):
        missing = []
        if sys.version_info < (3, 11):
            missing.append('Install Python 3.11 or newer, then reopen setup.')
        try:
            dtk_asset()
        except RuntimeError as error:
            missing.append(str(error))
        for tool, advice in (
            ('git', 'Install Git, then reopen setup.'),
            ('cc', 'Install Xcode Command Line Tools on Mac (xcode-select --install), or a C compiler on Linux.'),
            ('c++', 'Install a C++23 compiler: Xcode Command Line Tools on Mac, GCC 13 or newer on Linux.'),
            ('pkg-config', 'Install pkg-config (brew install pkg-config on Mac; pkg-config on Linux).'),
        ):
            if not shutil.which(tool, path=self.env['PATH']):
                missing.append(advice)
        if not (self.root / '.git').exists():
            missing.append('Use a Git clone of this project. The source ZIP does not contain the pinned dependencies.')
        if (self.root / 'extracted/GXXE01').exists() and not self.extracted():
            missing.append('The existing extracted/GXXE01 directory does not pass verification. It was left unchanged. Move it aside before importing a fresh disc.')
        return missing

    def state(self):
        with self.lock:
            return dict(busy=self.busy, phase=self.phase, error=self.error,
                        lines=self.lines[-120:], disc=self.disc.name if self.disc else '',
                        extracted=self.extracted(), prepared=self.prepared(),
                        missing=self.prerequisites(), platform=sys.platform)

    def say(self, text):
        with self.lock:
            self.lines.append(str(text))
            self.lines = self.lines[-200:]
            self.log.parent.mkdir(parents=True, exist_ok=True)
            with self.log.open('a', encoding='utf-8') as output:
                output.write(str(text) + '\n')

    def stage(self, name):
        self.check_cancel()
        with self.lock:
            self.phase = name
        self.say('\n' + name)

    def check_cancel(self):
        if self.cancel.is_set():
            raise RuntimeError('Setup stopped. Your disc, saves, and completed build files were kept. Start again to resume.')

    def command(self, *args):
        self.check_cancel()
        self.say('$ ' + ' '.join(map(str, args)))
        with self.lock:
            self.check_cancel()
            self.process = subprocess.Popen(list(map(str, args)), cwd=self.root, env=self.env,
                                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                            text=True, errors='replace', start_new_session=True)
            process = self.process
        try:
            for line in process.stdout:
                self.say(line.rstrip())
            code = process.wait()
            self.check_cancel()
            if code:
                raise RuntimeError('This step failed. The output below has the details. Fix the reported dependency or error, then start again; completed work is reused.')
        finally:
            with self.lock:
                self.process = None

    def stop(self):
        self.cancel.set()
        with self.lock:
            process = self.process
            if process and process.poll() is None:
                try:
                    os.killpg(process.pid, signal.SIGTERM)
                except ProcessLookupError:
                    pass

    def extraction_tool(self):
        name = dtk_asset()
        target = self.root / '.cache/setup-tools' / DTK_VERSION / name
        expected = DTK_HASHES[name]
        if target.is_file():
            if digest(target) != expected:
                raise RuntimeError('The cached extraction tool failed verification. Move .cache/setup-tools aside and retry.')
            target.chmod(0o755)
            return target
        target.parent.mkdir(parents=True, exist_ok=True)
        temporary = target.with_suffix('.download')
        url = f'https://github.com/encounter/decomp-toolkit/releases/download/{DTK_VERSION}/{name}'
        try:
            with urlopen(url, timeout=60) as source, temporary.open('wb') as output:
                while chunk := source.read(1024 * 1024):
                    self.check_cancel()
                    output.write(chunk)
            if digest(temporary) != expected:
                raise RuntimeError('The extraction-tool download failed its SHA-256 check. It was not executed.')
            temporary.chmod(0o755)
            temporary.replace(target)
        finally:
            temporary.unlink(missing_ok=True)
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
            record.write_text(json.dumps({'path': str(target.relative_to(self.root))}))
            with self.lock:
                self.disc = target
                self.phase = 'Disc selected'
            return target
        finally:
            partial.unlink(missing_ok=True)
            with self.lock:
                self.busy = False

    def start(self):
        with self.lock:
            if self.busy:
                raise ValueError('Setup is already running.')
            missing = self.prerequisites()
            if missing:
                raise ValueError('\n'.join(missing))
            if not self.extracted() and not self.disc:
                raise ValueError('Choose your disc image first.')
            self.cancel.clear()
            self.busy = True
            self.error = ''
            self.phase = 'Starting'
        threading.Thread(target=self.work, daemon=True).start()

    def work(self):
        try:
            self.stage('1 of 6 · Extract and verify your USA disc')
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
            self.stage('2 of 6 · Prepare local build tools')
            if not (self.tools / 'python3').is_file():
                self.command(sys.executable, '-m', 'venv', self.tools.parent)
            self.command(self.tools / 'python3', '-m', 'pip', 'install', 'cmake==4.4.4', 'ninja==1.13.0')
            self.stage('3 of 6 · Check the compiler')
            self.command('cmake', '-S', self.root / 'scripts/compiler-check', '-B', self.root / 'build/setup/compiler', '-G', 'Ninja')
            self.command('cmake', '--build', self.root / 'build/setup/compiler')
            self.stage('4 of 6 · Fetch pinned project dependencies')
            self.command('git', 'submodule', 'update', '--init', '--recursive', '--jobs', '2')
            self.stage('5 of 6 · Build the game and settings')
            # Existing Ninja/module/translation caches are reused by the normal entrypoint.
            self.command(sys.executable, self.root / 'scripts/xd.py', '--jobs', '4', 'build')
            self.command(sys.executable, self.root / 'scripts/xd.py', 'probe')
            self.stage('6 of 6 · Finish setup')
            if sys.platform == 'darwin':
                self.command(sys.executable, self.root / 'scripts/install_mac.py', '--project', self.root)
            with self.lock:
                self.phase = 'Ready to open settings'
            self.say('Build and module probe passed. Gameplay and frame rate are not checked by setup.')
        except Exception as error:
            with self.lock:
                self.error = str(error)
                self.phase = 'Setup stopped'
            self.say(str(error))
        finally:
            with self.lock:
                self.busy = False

    def keep_partial(self, partial):
        destination = self.root / 'build/setup' / ('incomplete-extraction-' + uuid.uuid4().hex)
        destination.parent.mkdir(parents=True, exist_ok=True)
        partial.rename(destination)
        self.say('Incomplete extraction preserved at ' + str(destination))

    def launch(self):
        with self.lock:
            if self.busy or not self.prepared():
                raise ValueError('Finish setup before opening settings.')
        app = self.root / 'build/mac/Pokemon XD.app'
        if sys.platform == 'darwin' and app.is_dir():
            args = ['open', str(app)]
        else:
            args = [sys.executable, str(self.root / 'scripts/xd.py'), 'settings']
        self.log.parent.mkdir(parents=True, exist_ok=True)
        with self.log.open('a') as output:
            subprocess.Popen(args, cwd=self.root, env=self.env, stdout=output, stderr=subprocess.STDOUT,
                             start_new_session=True)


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
            try:
                if route == 'disc':
                    self.connection.settimeout(60)
                    length = int(self.headers.get('Content-Length', '0'))
                    setup.receive_disc(self.rfile, length, unquote(self.headers.get('X-Disc-Name', '')))
                elif route in ('start', 'stop', 'launch'):
                    getattr(setup, route)()
                else:
                    self.reply({'error': 'Not found'}, 404)
                    return
                self.reply({'ok': True})
            except (ValueError, OSError) as error:
                self.reply({'error': str(error)}, 400)
    return Handler


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--no-browser', action='store_true')
    args = parser.parse_args()
    if sys.version_info < (3, 11):
        parser.error('Install Python 3.11 or newer, then reopen setup.')
    # A process lock prevents two assistants from changing the same build tree.
    if sys.platform not in ('darwin', 'linux'):
        parser.error('Native Windows game setup is not supported. Use a supported Mac or Linux machine.')
    import fcntl
    lock_path = ROOT / '.cache/setup.lock'
    lock_path.parent.mkdir(parents=True, exist_ok=True)
    with lock_path.open('w') as process_lock:
        try:
            fcntl.flock(process_lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except BlockingIOError:
            parser.error('Setup is already open for this checkout. Return to its browser tab or close its terminal first.')
        setup = Setup()
        token = secrets.token_urlsafe(24)
        server = ThreadingHTTPServer(('127.0.0.1', 0), handler(setup, token))
        url = f'http://127.0.0.1:{server.server_port}/{token}/'
        print('XD setup is running locally. Your disc stays on this computer.\n' + url, flush=True)
        print('Keep this terminal open. Press Ctrl+C here to stop the assistant.', flush=True)
        if not args.no_browser:
            webbrowser.open(url)
        try:
            server.serve_forever()
        except KeyboardInterrupt:
            setup.stop()
        finally:
            server.server_close()


if __name__ == '__main__':
    main()
