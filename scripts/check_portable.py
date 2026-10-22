#!/usr/bin/env python3
"""Disc-free source checks; build only small portable test executables."""
from pathlib import Path
import os
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / 'build/portable-tests'


def run(*args):
    subprocess.run(list(map(str, args)), cwd=ROOT, check=True)


def main():
    OUT.mkdir(parents=True, exist_ok=True)
    run(sys.executable, '-m', 'unittest', 'discover', '-s', 'tests', '-p', 'packaging_test.py', '-v')
    run(sys.executable, '-m', 'unittest', 'discover', '-s', 'tests', '-p', 'setup_test.py', '-v')
    for path in (ROOT / 'scripts').glob('*.command'):
        run('bash', '-n', path)
    for path in (ROOT / 'Setup Mac.command', ROOT / 'Setup Linux.sh'):
        run('sh', '-n', path)
    for name in ('camera', 'enhancements', 'gameplay', 'camera_ranges'):
        executable = OUT / name
        run(os.environ.get('CC', 'gcc'), '-std=c11',
            '-I', ROOT / 'lib/ModernGekko/include',
            ROOT / f'tests/{name}_test.c', '-lm', '-o', executable)
        run(executable)
    for name in ('settings', 'saves', 'widescreen', 'game_setup'):
        sources = [ROOT / f'tests/{name}_test.cpp']
        if name == 'settings':
            sources.append(ROOT / 'lib/ModernGekko/tools/frontend_config.cpp')
        libraries = ['-pthread', *(['-ldl'] if sys.platform.startswith('linux') else [])] if name == 'game_setup' else []
        executable = OUT / name
        run(os.environ.get('CXX', 'g++'), '-std=c++20', '-Wall', '-Wextra',
            '-I', ROOT / 'frontend', '-I', ROOT / 'lib/ModernGekko/tools',
            *sources, *libraries, '-o', executable)
        run(executable)


if __name__ == '__main__':
    main()
