"""First-run contracts with synthetic inputs; no game build or network downloads."""
from http.client import HTTPConnection
from http.server import ThreadingHTTPServer
import importlib.util
import io
import json
import os
from pathlib import Path
import sys
import tempfile
import threading
import time
import unittest
from types import SimpleNamespace
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'scripts'))
spec = importlib.util.spec_from_file_location('xd_setup', ROOT / 'scripts/setup.py')
setup = importlib.util.module_from_spec(spec)
spec.loader.exec_module(setup)


class SetupTests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory()
        self.addCleanup(self.temporary.cleanup)
        self.root = Path(self.temporary.name).resolve()
        (self.root / '.git').mkdir()
        self.app = setup.OlderSetup(self.root)

    def test_assets_and_platform_rejection(self):
        self.assertEqual(setup.dtk_asset('darwin', 'arm64'), 'dtk-macos-arm64')
        self.assertEqual(setup.dtk_asset('linux', 'AMD64'), 'dtk-linux-x86_64')
        self.assertEqual(setup.dtk_asset('win32', 'AMD64'), 'dtk-windows-x86_64.exe')
        for system, arch in [('win32', 'ARM64'), ('linux', 'i686'), ('freebsd14', 'amd64')]:
            with self.assertRaises(RuntimeError):
                setup.dtk_asset(system, arch)

    def test_upload_private_name_collision_and_resume(self):
        first = self.app.receive_disc(io.BytesIO(b'one'), 3, '../../private.rvz')
        second = self.app.receive_disc(io.BytesIO(b'two'), 3, '../../private.rvz')
        self.assertNotEqual(first, second)
        self.assertTrue(first.is_relative_to(self.root / 'iso/setup-import'))
        self.assertEqual(first.read_bytes(), b'one')
        self.assertEqual(setup.Setup(self.root).disc, second)
        record = self.root / 'build/setup/disc.json'
        record.write_text(json.dumps({'path': '../outside.rvz'}))
        self.assertIsNone(setup.Setup(self.root).disc)

    def test_interrupted_and_invalid_uploads(self):
        for size, name in [(0, 'disc.rvz'), (setup.MAX_DISC + 1, 'disc.iso'), (1, 'disc.zip')]:
            with self.assertRaises(ValueError):
                self.app.receive_disc(io.BytesIO(b'x'), size, name)
        with self.assertRaises(ValueError):
            self.app.receive_disc(io.BytesIO(b'short'), 20, 'disc.iso')
        self.assertFalse(self.app.busy)
        self.assertFalse(list(self.root.rglob('*.upload')))
        self.assertIsNone(self.app.disc)

    def test_busy_upload_cannot_overwrite_selection(self):
        self.app.busy = True
        with self.assertRaises(ValueError):
            self.app.receive_disc(io.BytesIO(b'x'), 1, 'disc.iso')

    def test_download_hash_mismatch_never_installs(self):
        with patch.object(setup, 'dtk_asset', return_value='dtk-linux-x86_64'), \
             patch.object(setup, 'urlopen', return_value=io.BytesIO(b'not the toolkit')):
            with self.assertRaisesRegex(RuntimeError, 'SHA-256'):
                self.app.extraction_tool()
        self.assertFalse(list(self.root.rglob('*.download')))
        self.assertFalse((self.root / '.cache/setup-tools/v1.8.4/dtk-linux-x86_64').exists())

    def test_cached_tool_checked_before_reuse(self):
        target = self.root / '.cache/setup-tools/v1.8.4/dtk-linux-x86_64'
        target.parent.mkdir(parents=True)
        target.write_bytes(b'bad cache')
        with patch.object(setup, 'dtk_asset', return_value=target.name):
            with self.assertRaisesRegex(RuntimeError, 'failed verification'):
                self.app.extraction_tool()

    def test_valid_download_verified_then_reused(self):
        name = 'dtk-linux-x86_64'
        data = b'synthetic tool'
        expected = setup.hashlib.sha256(data).hexdigest()
        with patch.object(setup, 'dtk_asset', return_value=name), \
             patch.dict(setup.DTK_HASHES, {name: expected}), \
             patch.object(setup, 'urlopen', return_value=io.BytesIO(data)) as download:
            target = self.app.extraction_tool()
            self.assertEqual(target.read_bytes(), data)
            self.assertEqual(self.app.extraction_tool(), target)
            self.assertEqual(download.call_count, 1)

    def pipeline(self, fresh=False, fail=None, mac=False):
        sentinel = self.root / 'build/user/GC/USA/Card A/test.gci'
        sentinel.parent.mkdir(parents=True, exist_ok=True)
        sentinel.write_bytes(b'preserve this save')
        self.app.disc = self.root / 'iso/disc.rvz'
        verified = not fresh
        calls = []
        def verify(path):
            if not verified:
                raise RuntimeError('unsupported input')
        def command(*args):
            nonlocal verified
            parts = tuple(map(str, args))
            calls.append(parts)
            if 'extract' in parts:
                partial = self.root / 'extracted/GXXE01.partial'
                partial.mkdir(parents=True)
                (partial / 'test').write_bytes(b'partial extraction')
                if fail == 'extract':
                    raise RuntimeError('unsupported input')
                partial.rename(self.root / 'extracted/GXXE01')
                verified = True
            if fail and fail in parts:
                raise RuntimeError('synthetic failure')
        self.app.busy = True
        with patch.object(setup, 'verify_game', side_effect=verify), \
             patch.object(self.app, 'command', side_effect=command), \
             patch.object(self.app, 'extraction_tool', return_value=Path('/fake/dtk')), \
             patch.object(setup.sys, 'platform', 'darwin' if mac else 'linux'):
            self.app.work()
        self.assertFalse(self.app.busy)
        self.assertEqual(sentinel.read_bytes(), b'preserve this save')
        return calls

    def test_fresh_flow_and_reuse(self):
        calls = self.pipeline(fresh=True)
        self.assertTrue(any('extract' in call for call in calls))
        self.assertEqual(self.app.phase, 'Ready to play')
        calls = self.pipeline()
        self.assertFalse(any('extract' in call for call in calls))

    def test_wrong_disc_preserves_partial_and_save(self):
        self.pipeline(fresh=True, fail='extract')
        self.assertIn('unsupported input', self.app.error)
        self.assertFalse((self.root / 'extracted/GXXE01.partial').exists())
        self.assertEqual(len(list((self.root / 'build/setup').glob('incomplete-extraction-*'))), 1)

    def test_build_failure_and_mac_packaging_order(self):
        calls = self.pipeline(fail='build', mac=True)
        self.assertFalse(any('probe' in call for call in calls))
        self.assertIn('synthetic failure', self.app.error)
        calls = self.pipeline(mac=True)
        probe = next(i for i, call in enumerate(calls) if 'probe' in call)
        package = next(i for i, call in enumerate(calls) if any(p.endswith('install_mac.py') for p in call))
        self.assertLess(probe, package)

    def test_cancelled_worker_never_starts_command(self):
        self.app.cancel.set()
        with patch.object(self.app, 'command') as command:
            self.app.work()
        command.assert_not_called()
        self.assertIn('Setup stopped', self.app.error)

    def test_bad_existing_extraction_blocks_start(self):
        (self.root / 'extracted/GXXE01').mkdir(parents=True)
        with patch.object(setup, 'dtk_asset', return_value='dtk-linux-x86_64'), \
             patch.object(setup.shutil, 'which', return_value='/tool'):
            self.assertTrue(any('left unchanged' in m['text'] for m in self.app.prerequisites()))

    def test_stop_terminates_and_reaps_active_child(self):
        errors = []
        def run():
            try:
                self.app.command(sys.executable, '-u', '-c', 'import time; print("ready",flush=True); time.sleep(30)')
            except RuntimeError as error:
                errors.append(str(error))
        thread = threading.Thread(target=run)
        thread.start()
        deadline = time.monotonic() + 5
        while self.app.process is None and time.monotonic() < deadline:
            time.sleep(.01)
        process = self.app.process
        try:
            self.app.stop()
            thread.join(5)
            self.assertFalse(thread.is_alive())
            self.assertIsNotNone(process)
            self.assertIsNotNone(process.poll())
            self.assertTrue(any('Setup stopped' in error for error in errors))
        finally:
            if process and process.poll() is None:
                process.kill()
            thread.join(5)

    def native(self, fail=None):
        """Runs the native setup with commands that only create the files they would build."""
        app = setup.NativeSetup(self.root)
        calls = []

        def command(*args, env=None):
            parts = tuple(map(str, args))
            calls.append(parts)
            if fail and fail in parts:
                raise RuntimeError('synthetic failure')
            for word, made in (('link', app.game), ('xdrender', app.bridge_build / app.bridge), ('galeforce', app.launcher)):
                if word in parts:
                    made.parent.mkdir(parents=True, exist_ok=True)
                    made.write_bytes(b'built')
            if any(p.endswith('package_native_mac.py') for p in parts):
                app.app.mkdir(parents=True, exist_ok=True)
        for name in ('port/hooks.txt', 'port/src/a.cpp', 'scripts/port_guest.py'):
            path = self.root / name
            path.parent.mkdir(parents=True, exist_ok=True)
            if not path.exists():
                path.write_text('source')
        app.busy = True
        with patch.object(setup, 'verify_game'), patch.object(app, 'command', side_effect=command), \
             patch.object(app, 'compiler'), \
             patch.object(setup.port_toolchain, 'windows', return_value=(None, None, None)), \
             patch.object(setup.port_toolchain, 'windows_environment', return_value={'Path': 'x'}):
            app.work()
        self.assertFalse(app.busy)
        return app, calls

    def test_native_flow_reuses_an_unchanged_game(self):
        app, calls = self.native()
        self.assertEqual((app.error, app.phase), ('', 'Ready to play'))
        self.assertTrue(any('link' in call for call in calls))
        self.assertEqual((app.port / app.bridge).read_bytes(), b'built')
        app, calls = self.native()
        self.assertFalse(any('link' in call for call in calls))
        (self.root / 'port/src/a.cpp').write_text('changed')
        app, calls = self.native()
        self.assertTrue(any('link' in call for call in calls))

    def test_native_failed_link_is_retried(self):
        self.native()
        (self.root / 'port/src/a.cpp').write_text('changed')
        app, _ = self.native(fail='link')
        self.assertIn('synthetic failure', app.error)
        (self.root / 'port/src/a.cpp').write_text('source')
        _, calls = self.native()
        self.assertTrue(any('link' in call for call in calls))

    def test_native_removes_only_its_own_disc_copy(self):
        self.app.receive_disc(io.BytesIO(b'one'), 3, 'disc.rvz')
        copy = self.app.disc
        app, _ = self.native()
        self.assertFalse(copy.exists())
        self.assertIsNone(app.disc)
        mine = self.root / 'mine.rvz'
        mine.write_bytes(b'original')
        app.disc = mine
        app.drop_imported_disc()
        self.assertTrue(mine.exists())

    def app_rows(self, folder):
        rows = {}
        for line in (folder / 'state.txt').read_text(encoding='utf-8').splitlines():
            key, value = line.split('=', 1)
            rows.setdefault(key, []).append(value)
        return rows

    def test_launcher_runs_setup_from_the_players_disc(self):
        disc = self.root / 'my disc.rvz'
        disc.write_bytes(b'disc')
        app, folder, used = setup.NativeSetup(self.root), self.root / 'build/setup/app', []
        app.prerequisites = lambda: []

        def work():
            used.append(app.disc)
            app.stage(2)
            app.say('back\\slash\ttab')
        app.work = work
        self.assertEqual(setup.in_app(app, folder, 'start', disc), 0)
        rows = self.app_rows(folder)
        self.assertEqual(used, [disc])
        self.assertTrue(disc.is_file())
        self.assertFalse((self.root / 'iso').exists())
        self.assertEqual((rows['running'], rows['step'], rows['name']), (['0'], ['2'], list(app.steps)))
        self.assertIn('back\\\\slash\\ttab', rows['line'])

    def test_launcher_sees_what_is_missing_and_bad_discs(self):
        app, folder = setup.NativeSetup(self.root), self.root / 'app'
        app.prerequisites = lambda: [setup.need('Get Git.', ('winget', 'x'), 'git')]
        self.assertEqual(setup.in_app(app, folder, 'check'), 0)
        self.assertEqual(self.app_rows(folder)['missing'], ['Get Git.\twinget x\tgit'])
        self.assertEqual(setup.in_app(app, folder, 'start', self.root / 'absent.iso'), 1)
        self.assertIn('Choose an existing', self.app_rows(folder)['error'][0])

    def test_launcher_cancels_through_a_file(self):
        app, folder = setup.NativeSetup(self.root), self.root / 'app'
        app.prerequisites = lambda: []
        app.extracted = lambda: True

        def extract():
            (folder / 'cancel').touch()
            self.assertTrue(app.cancel.wait(10))
        app.extract, app.build = extract, app.check_cancel
        self.assertEqual(setup.in_app(app, folder, 'start'), 1)
        self.assertEqual(self.app_rows(folder)['error'], [setup.STOPPED])
        self.assertFalse((folder / 'cancel').exists())

    def test_update_replaces_the_downloaded_launcher(self):
        app = setup.NativeSetup(self.root)
        app.command = lambda *args, **kwargs: None
        inside = self.root / 'Galeforce.app/Contents'
        mac = sys.platform == 'darwin'
        target = inside / 'MacOS/Galeforce' if mac else self.root / app.launcher.name
        (app.launcher_build / 'Sys').mkdir(parents=True)
        (app.launcher_build / 'Sys/font').write_text('new')
        app.launcher.write_bytes(b'new')
        app.refresh_download()
        self.assertFalse(target.exists())  # a source clone has none
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(b'old')
        app.refresh_download()
        self.assertEqual(target.read_bytes(), b'new')
        self.assertTrue(((inside / 'Resources' if mac else self.root) / 'Sys/font').is_file())

    def test_a_signed_launcher_is_replaced_only_by_a_new_build(self):
        app, signed = setup.NativeSetup(self.root), []
        inside = self.root / 'Galeforce.app/Contents'
        target = inside / 'MacOS/Galeforce'
        with patch.object(setup.sys, 'platform', 'darwin'):
            def sign(*args, **kwargs):
                target.write_bytes(target.read_bytes() + b' signed')
                signed.append(args[0])
            app.command = sign
            (app.launcher_build / 'Sys').mkdir(parents=True)
            target.parent.mkdir(parents=True)
            target.write_bytes(b'old')
            app.launcher.write_bytes(b'new')
            app.refresh_download()
            app.refresh_download()
            self.assertEqual((target.read_bytes(), signed), (b'new signed', ['codesign']))
            app.launcher.write_bytes(b'newer')
            app.refresh_download()
            self.assertEqual(target.read_bytes(), b'newer signed')

    def test_half_made_tools_are_made_again(self):
        app, commands = setup.NativeSetup(self.root), []
        app.command = lambda *args, **kwargs: commands.append([str(a) for a in args])
        app.python.parent.mkdir(parents=True)
        app.python.write_bytes(b'')
        with patch.object(setup.subprocess, 'run', return_value=SimpleNamespace(returncode=1)):
            app.local_tools()
        self.assertIn('--clear', commands[0])
        commands.clear()
        with patch.object(setup.subprocess, 'run', return_value=SimpleNamespace(returncode=0)):
            app.local_tools()
        self.assertEqual(len(commands), 1)

    def test_running_launcher_can_be_replaced(self):
        app = setup.NativeSetup(self.root)
        app.say = lambda text: None
        program = self.root / 'Galeforce.exe'
        program.write_bytes(b'old')
        with patch.object(sys, 'platform', 'win32'), patch.object(Path, 'open', side_effect=PermissionError):
            with app.replaceable(program):
                pass
        self.assertEqual(program.read_bytes(), b'old')
        self.assertEqual((self.root / 'Galeforce.previous.exe').read_bytes(), b'old')

    def test_missing_items_carry_their_command(self):
        item = setup.need('Missing', ('winget', 'install', 'a b'), 'git')
        self.assertEqual(item, {'text': 'Missing', 'command': 'winget install "a b"', 'install': 'git'})

    def test_antivirus_block_is_explained(self):
        with self.assertRaisesRegex(RuntimeError, 'antivirus'):
            self.app.command(sys.executable, '-c', 'print("OSError: [WinError 225] blocked"); raise SystemExit(1)')

    def test_long_windows_path_is_refused_before_building(self):
        root = Path('C:/' + 'x' * setup.WINDOWS_PATH_LIMIT)
        native = SimpleNamespace(root=root, which=lambda tool: tool, prepared=lambda: False)
        with patch.object(setup.sys, 'platform', 'win32'), patch.object(setup.port_toolchain, 'windows', return_value=True), \
                patch.object(setup.port_toolchain, 'llvm', return_value=root), \
                patch.object(setup.shutil, 'disk_usage', return_value=SimpleNamespace(free=1 << 40)):
            self.assertIn('too long', setup.NativeSetup.requirements(native)[0]['text'])
            native.root = Path('C:/Galeforce')
            self.assertEqual(setup.NativeSetup.requirements(native), [])

    def test_unknown_installer_is_refused(self):
        with self.assertRaises(ValueError):
            setup.NativeSetup(self.root).install('anything')

    def test_loopback_token_and_origin_checks(self):
        server = ThreadingHTTPServer(('127.0.0.1', 0), setup.handler(self.app, 'test-token'))
        thread = threading.Thread(target=server.serve_forever, daemon=True)
        thread.start()
        try:
            def request(path, method='GET', body=None, headers=None):
                conn = HTTPConnection('127.0.0.1', server.server_port, timeout=5)
                conn.request(method, path, body, headers or {})
                response = conn.getresponse()
                result = response.status, response.read()
                conn.close()
                return result
            self.assertEqual(request('/wrong/state')[0], 404)
            self.assertEqual(request('/test-token/state', headers={'Host': 'evil.example'})[0], 404)
            self.assertEqual(request('/test-token/state', headers={'Origin': 'https://evil.example'})[0], 404)
            self.assertEqual(request('/test-token/')[0], 200)
            self.assertEqual(request('/test-token/state')[0], 200)
            code, body = request('/test-token/disc', 'POST', b'synthetic', {'X-Disc-Name': '..%2Ffixture.rvz'})
            self.assertEqual(code, 200)
            self.assertEqual(self.app.disc.read_bytes(), b'synthetic')
            self.assertEqual(request('/test-token/start', 'GET')[0], 404)
        finally:
            server.shutdown()
            server.server_close()
            thread.join()


if __name__ == '__main__':
    unittest.main()
