#!/usr/bin/env python3
"""Disc-free source checks; build only small portable test executables."""
from pathlib import Path
import os
import shutil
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
    for name in ('settings', 'saves', 'widescreen', 'game_setup', 'fallback_ranges', 'hook_filter', 'native_regions',
                 'direct_calls', 'port_guest'):
        sources = [ROOT / f'tests/{name}_test.cpp']
        if name == 'settings':
            sources.append(ROOT / 'lib/ModernGekko/tools/frontend_config.cpp')
        if name == 'port_guest':
            sources.append(ROOT / 'port/src/guest.cpp')
        libraries = ['-pthread', *(['-ldl'] if sys.platform.startswith('linux') else [])] if name == 'game_setup' else []
        executable = OUT / name
        run(os.environ.get('CXX', 'g++'), '-std=c++20', '-Wall', '-Wextra',
            '-I', ROOT / 'frontend', '-I', ROOT / 'lib/ModernGekko/tools',
            '-I', ROOT / 'port/include',
            *sources, *libraries, '-o', executable)
        run(executable)
    # Configure the real mod-loader patch without recursive hardware dependencies.
    project = OUT / 'hooks-project'
    source = project / 'src/runtime/mod_loader.cpp'
    source.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy2(ROOT / 'lib/ModernGekko/src/runtime/mod_loader.cpp', source)
    (project / 'CMakeLists.txt').write_text(f'''cmake_minimum_required(VERSION 3.20)
project(hook_checks LANGUAGES CXX)
add_library(moderngekko STATIC src/runtime/mod_loader.cpp)
include("{ROOT}/frontend/hooks.cmake")
target_include_directories(moderngekko PUBLIC "{ROOT}/lib/ModernGekko/include")
target_compile_features(moderngekko PUBLIC cxx_std_20)
add_executable(hook-registers "{ROOT}/tests/hook_registers_test.cpp")
target_link_libraries(hook-registers PRIVATE moderngekko)
''')
    hook_build = OUT / 'hooks-build'
    run('cmake', '-S', project, '-B', hook_build)
    run('cmake', '--build', hook_build, '--target', 'hook-registers', '-j', '2')
    run(hook_build / 'hook-registers')
    # Emit and execute synthetic instructions through the patched translator.
    codegen_build = OUT / 'codegen-build'
    run('cmake', '-S', ROOT / 'lib/DolRecomp', '-B', codegen_build,
        '-DCMAKE_BUILD_TYPE=Release', '-DBUILD_TESTING=ON',
        f'-DCMAKE_PROJECT_DolRecomp_INCLUDE={ROOT}/frontend/codegen.cmake')
    checks = ('xd-clz-check', 'xd-direct-calls-check', 'xd-native-services-check')
    run('cmake', '--build', codegen_build, '--target', *checks, '-j', '2')
    for check in checks:
        run(codegen_build / check)


if __name__ == '__main__':
    main()
