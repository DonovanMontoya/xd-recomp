#!/usr/bin/env python3
"""Private local Mac installation/update; never downloads or distributes a game."""
import argparse
from datetime import datetime
from pathlib import Path
import shutil
import subprocess
import sys
from version import settings_version

ROOT = Path(__file__).resolve().parents[1]


def run(*args, cwd=None):
    subprocess.run(list(map(str, args)), cwd=cwd, check=True)


def check_version(executable, expected):
    actual = subprocess.check_output([str(executable), '--version'], text=True).strip()
    if actual != f'XD Settings {expected}':
        raise RuntimeError(f'Stale launcher: {actual!r}; expected XD Settings {expected}')


def install(project, payload=None):
    """Reuse an existing private module. Roll back app and overlaid sources on failure."""
    project = project.resolve()
    if not (project / 'scripts/xd.py').is_file():
        raise RuntimeError('Select an XD source checkout, not a copied application.')
    # Verify before modifying sources or moving the existing app.
    run(sys.executable, project / 'scripts/xd.py', 'verify', cwd=project)
    if not (project / 'build/module/gGXXE01_recomp.dylib').is_file():
        raise RuntimeError('Build your own game module with ./xd build first; installer does not build it.')
    expected = settings_version(payload or project)
    app = project / 'build/mac/Pokemon XD.app'
    backup = project / 'build/installer-backup' / datetime.now().strftime('%Y%m%d-%H%M%S-%f')
    backup.mkdir(parents=True)
    changes = []
    moved_app = False
    packaging = False
    try:
        if payload:
            # Source-only updates: explicit script allowlist and tracked frontend source types.
            sources = list((payload / 'frontend').glob('*'))
            sources += [payload / 'scripts' / name for name in
                        ('xd.py', 'package_mac.py', 'version.py', 'install_mac.py')]
            if (payload / 'frontend/module.cmake').is_file():
                sources.append(payload / 'scripts/module_support.py')
            for source in sources:
                if not source.is_file() or source.suffix not in ('.c', '.cpp', '.h', '.hpp', '.cmake', '.py', '.md'):
                    raise RuntimeError(f'Invalid or missing source payload: {source}')
                relative = source.relative_to(payload)
                target = project / relative
                saved = backup / 'source' / relative
                existed = target.exists()
                if existed:
                    saved.parent.mkdir(parents=True, exist_ok=True)
                    shutil.copy2(target, saved)
                changes.append((target, saved, existed))
                target.parent.mkdir(parents=True, exist_ok=True)
                shutil.copy2(source, target)
        run(sys.executable, project / 'scripts/xd.py', 'runtime', cwd=project)
        check_version(project / 'lib/ModernGekko/build/xd-settings', expected)
        if app.exists():
            app.rename(backup / app.name)
            moved_app = True
        packaging = True
        run(sys.executable, project / 'scripts/package_mac.py', cwd=project)
        check_version(app / 'Contents/MacOS/xd-settings', expected)
    except BaseException:
        if packaging and app.exists():
            app.rename(backup / 'Incomplete Pokemon XD.app')
        if moved_app:
            (backup / app.name).rename(app)
        for target, saved, existed in reversed(changes):
            if existed:
                shutil.copy2(saved, target)
            else:
                target.unlink(missing_ok=True)
        print(f'Installation failed; previous app and source files restored. Backup: {backup}', file=sys.stderr)
        raise
    print(f'Installed private app: {app}\nBackup: {backup}\nDo not redistribute this app: it contains your game data and module.')
    return app


def repair_text():
    # Historical shortcut, also applied by the current settings frontend on save.
    import re
    path = Path.home() / 'Library/Application Support/Pokemon XD Recomp/GameSettings/GXXE01.ini'
    path.parent.mkdir(parents=True, exist_ok=True)
    text = path.read_text() if path.exists() else ''
    if path.exists():
        shutil.copy2(path, path.with_name(path.name + '.backup-' + datetime.now().strftime('%Y%m%d-%H%M%S-%f')))
    section = ''
    lines = []
    for line in text.splitlines():
        match = re.fullmatch(r'\s*\[([^]]+)\]\s*', line)
        if match:
            section = match[1]
        if section == 'Video_Settings' and re.match(r'\s*SafeTextureCacheColorSamples\s*=', line):
            continue
        lines.append(line)
    lines += ['', '[Video_Settings]', 'SafeTextureCacheColorSamples = 0']
    temporary = path.with_name(path.name + '.tmp')
    temporary.write_text('\n'.join(lines) + '\n')
    temporary.replace(path)
    print(f'Updated {path}; existing configuration was backed up.')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--project', type=Path)
    parser.add_argument('--payload', type=Path)
    parser.add_argument('--repair-text', action='store_true')
    args = parser.parse_args()
    if sys.platform != 'darwin':
        parser.error('Run this installer on the target Mac.')
    for name in ('moderngekko-run', 'xd-settings'):
        if subprocess.run(['pgrep', '-x', name], stdout=subprocess.DEVNULL).returncode == 0:
            parser.error('Close Pokemon XD and its settings window first.')
    if args.repair_text:
        repair_text()
        return
    project = args.project
    if project is None:
        if (ROOT / 'xd').is_file():
            project = ROOT
        else:
            project = Path(subprocess.check_output(['osascript', '-e',
                'POSIX path of (choose folder with prompt "Choose your existing XD source checkout")'], text=True).strip())
    payload = args.payload or (ROOT / 'payload' if (ROOT / 'payload').is_dir() else None)
    app = install(project, payload)
    run('open', '-n', app)


if __name__ == '__main__':
    main()
