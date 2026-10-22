"""Disc-free installer/version contract tests; no native app is executed."""
import plistlib
from types import SimpleNamespace
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'scripts'))
import install_mac
import package_mac
import package_release
from version import settings_version


class PackagingTests(unittest.TestCase):
    def test_shared_version(self):
        self.assertEqual(package_mac.SETTINGS_VERSION, settings_version())
        self.assertIn('#include "version.hpp"', (ROOT / 'frontend/settings.hpp').read_text())
        self.assertNotIn('SettingsVersion[]', (ROOT / 'frontend/settings.hpp').read_text())

    def test_version_rejects_missing_or_duplicate(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            (root / 'frontend').mkdir()
            for text in ('', 'SettingsVersion[] = "1.2.3";\n' * 2):
                (root / 'frontend/version.hpp').write_text(text)
                with self.assertRaises(ValueError):
                    settings_version(root)

    def test_text_repair_preserves_backup_and_other_settings(self):
        with tempfile.TemporaryDirectory() as directory:
            home = Path(directory)
            path = home / 'Library/Application Support/Pokemon XD Recomp/GameSettings/GXXE01.ini'
            path.parent.mkdir(parents=True)
            original = '[Video_Settings]\nSafeTextureCacheColorSamples = 128\nOther = True\n'
            path.write_text(original)
            with patch.object(install_mac.Path, 'home', return_value=home):
                install_mac.repair_text()
            self.assertIn('SafeTextureCacheColorSamples = 0', path.read_text())
            self.assertIn('Other = True', path.read_text())
            backups = list(path.parent.glob('*.backup-*'))
            self.assertEqual(len(backups), 1)
            self.assertEqual(backups[0].read_text(), original)

    def test_stale_executable_rejected(self):
        with patch.object(install_mac.subprocess, 'check_output', return_value='XD Settings 0.5.0\n'):
            with self.assertRaisesRegex(RuntimeError, 'Stale launcher'):
                install_mac.check_version(Path('fake'), settings_version())

    def test_package_metadata_and_private_layout(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            runtime = root / 'runtime'
            runner = runtime / 'build/moderngekko-run'
            module = root / 'build/module/gGXXE01_recomp.dylib'
            for path in (runner, module, runtime / 'build/xd-settings', runtime / 'build/xd-camera.dylib'):
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_text('synthetic binary')
            for path in (runtime / 'build/Sys', root / 'extracted/GXXE01', root / 'config'):
                path.mkdir(parents=True, exist_ok=True)
                (path / 'sentinel').write_text('synthetic resource')
            fake_xd = SimpleNamespace(verify_game=lambda: None, module_path=lambda: module,
                                      RUNNER=runner, RUNTIME=runtime)
            def output(command, **kwargs):
                return 'Mach-O' if command[0] == 'file' else f'XD Settings {settings_version()}\n'
            with patch.object(package_mac, 'ROOT', root), patch.object(sys, 'platform', 'darwin'), \
                 patch.dict(sys.modules, xd=fake_xd), \
                 patch.object(package_mac.subprocess, 'check_output', side_effect=output), \
                 patch.object(package_mac.subprocess, 'run'):
                package_mac.main()
                app = root / 'build/mac/Pokemon XD.app'
                info = plistlib.loads((app / 'Contents/Info.plist').read_bytes())
                self.assertEqual(info['CFBundleShortVersionString'], settings_version())
                self.assertEqual(info['CFBundleVersion'], settings_version())
                self.assertTrue((app / 'Contents/Resources/Game/sentinel').exists())
                self.assertIn('$HOME/Library/Application Support/Pokemon XD Recomp',
                              (app / 'Contents/MacOS/launch.sh').read_text())
                with self.assertRaisesRegex(SystemExit, 'already exists'):
                    package_mac.main()

    def transaction(self, failure=None, existing=True):
        with tempfile.TemporaryDirectory() as directory:
            project = Path(directory) / 'project'
            payload = Path(directory) / 'payload'
            for root in (project, payload):
                (root / 'scripts').mkdir(parents=True)
                (root / 'frontend').mkdir()
                shutil_source = ROOT / 'frontend/version.hpp'
                (root / 'frontend/version.hpp').write_text(shutil_source.read_text())
                for name in ('xd.py', 'package_mac.py', 'version.py', 'install_mac.py'):
                    (root / 'scripts' / name).write_text('old' if root == project else 'new')
            (payload / 'frontend/new.hpp').write_text('// new')
            (payload / 'frontend/camera_ranges.h').write_text('// hook ranges')
            (payload / 'frontend/camera_ranges.md').write_text('Hook audit notes')
            module = project / 'build/module/gGXXE01_recomp.dylib'
            module.parent.mkdir(parents=True)
            module.write_text('synthetic private module')
            app = project / 'build/mac/Pokemon XD.app'
            if existing:
                app.mkdir(parents=True)
                (app / 'marker').write_text('old app')
            user = project / 'build/user/card'
            user.parent.mkdir(parents=True)
            user.write_text('untouched save sentinel')
            calls = []

            def run(*args, **kwargs):
                calls.append(tuple(map(str, args)))
                phase = 'package' if str(args[1]).endswith('package_mac.py') else str(args[2])
                if phase == 'package':
                    app.mkdir(parents=True)
                    (app / 'marker').write_text('new app')
                if phase == failure:
                    raise RuntimeError('synthetic failure')

            def check(executable, expected):
                if failure == 'installed-version' and 'Contents' in str(executable):
                    raise RuntimeError('stale packaged app')
                if failure == 'built-version' and 'Contents' not in str(executable):
                    raise RuntimeError('stale built app')

            with patch.object(install_mac, 'run', side_effect=run), patch.object(install_mac, 'check_version', side_effect=check):
                if failure:
                    with self.assertRaises(RuntimeError):
                        install_mac.install(project, payload)
                    self.assertEqual((project / 'scripts/xd.py').read_text(), 'old')
                    self.assertFalse((project / 'frontend/new.hpp').exists())
                    self.assertFalse((project / 'frontend/camera_ranges.h').exists())
                    self.assertEqual(app.exists(), existing)
                    if existing:
                        self.assertEqual((app / 'marker').read_text(), 'old app')
                else:
                    install_mac.install(project, payload)
                    self.assertEqual((app / 'marker').read_text(), 'new app')
                    self.assertEqual((project / 'scripts/xd.py').read_text(), 'new')
                    self.assertEqual((project / 'frontend/camera_ranges.h').read_text(), '// hook ranges')
                    self.assertEqual((project / 'frontend/camera_ranges.md').read_text(), 'Hook audit notes')
                self.assertEqual(user.read_text(), 'untouched save sentinel')
                self.assertFalse(any('module' in call or 'build' in call for call in calls))

    def test_update_success(self):
        self.transaction()

    def test_first_install_success(self):
        self.transaction(existing=False)

    def test_rollbacks(self):
        for phase in ('verify', 'runtime', 'built-version', 'package', 'installed-version'):
            for existing in (True, False):
                with self.subTest(phase=phase, existing=existing):
                    self.transaction(phase, existing)



class ReleaseTests(unittest.TestCase):
    def test_audit_rejects_game_data(self):
        with tempfile.TemporaryDirectory() as directory:
            stage = Path(directory)
            (stage / 'Galeforce.app/Contents/Resources/Sys').mkdir(parents=True)
            (stage / 'Galeforce.app/Contents/Resources/Sys/sentinel').write_text('runtime data')
            package_release.audit(stage)
            for name in ('main.dol', 'disc.rvz', 'gGXXE01_recomp.dylib', 'module_tables.inc'):
                path = stage / 'Galeforce.app/Contents/Resources' / name
                path.write_text('private')
                with self.assertRaisesRegex(SystemExit, 'game data'):
                    package_release.audit(stage)
                path.unlink()
            (stage / 'GXXE01').mkdir()
            with self.assertRaisesRegex(SystemExit, 'game data'):
                package_release.audit(stage)

    def test_launch_script_uses_dedicated_profile_and_bundled_tools(self):
        script = package_release.LAUNCH_SCRIPT
        self.assertIn('$HOME/Library/Application Support/Pokemon XD Recomp', script)
        self.assertIn('--resources "$galeforce_resources"', script)
        self.assertNotIn('--game', script)
        self.assertNotIn('--module', script)

    def test_build_id_tracks_bundled_inputs(self):
        with tempfile.TemporaryDirectory() as directory:
            resources = Path(directory)
            for relative in ('tools/dolrecomp', 'recomp/module_export.c', 'toolchain/bin/clang'):
                (resources / relative).parent.mkdir(parents=True, exist_ok=True)
                (resources / relative).write_text(relative)
            first = package_release.build_id(resources)
            self.assertEqual(first, package_release.build_id(resources))
            (resources / 'recomp/module_export.c').write_text('changed')
            self.assertNotEqual(first, package_release.build_id(resources))

    def test_pinned_downloads_are_hashed(self):
        for name, expected in package_release.LLVM_ASSETS.values():
            self.assertRegex(expected, '^[0-9a-f]{64}$')
        for url, expected in package_release.LICENSES.values():
            self.assertTrue(url.startswith('https://'))
            self.assertRegex(expected, '^[0-9a-f]{64}$')


if __name__ == '__main__':
    unittest.main()
