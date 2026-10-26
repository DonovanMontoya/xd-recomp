#!/usr/bin/env python3
"""Prepare explicit module glue copies without modifying pinned sources."""
from pathlib import Path
import shutil
import sys

ROOT = Path(__file__).resolve().parents[1]
HEADERS = ('native_services.h', 'direct_calls.h', 'direct_calls_module.h')
EXPORT = 'staticrecomp_get_module;'


def write_if_changed(path, text):
    if not path.exists() or path.read_text() != text:
        path.write_text(text)


def prepare_cpu_header(include, destination):
    """GameCube modules skip the Wii MEM2 fast path; those addresses still use the MMU."""
    text = (Path(include) / 'core/cpu.h').read_text()
    needle = ('    // Check MEM2 (EXRAM) first as it is much more common in Wii titles\n'
              '    if (cpu->exram) {')
    if text.count(needle) != 1:
        raise RuntimeError('GameCube memory integration does not match pinned runtime header')
    text = text.replace(needle, (
        '    // XD is a GameCube title without MEM2. Any 0x9xxxxxxx access takes the\n'
        '    // external MMU path below, so skipping this check cannot change results.\n'
        '    if (0 && cpu->exram) {'))
    output = Path(destination) / 'core'
    output.mkdir(parents=True, exist_ok=True)
    # The header includes its siblings relative to itself.
    for sibling in (Path(include) / 'core').iterdir():
        if sibling.is_file() and sibling.name != 'cpu.h':
            write_if_changed(output / sibling.name, sibling.read_text())
    write_if_changed(output / 'cpu.h', text)


def prepare(source, destination):
    source = Path(source)
    destination = Path(destination)
    destination.mkdir(parents=True, exist_ok=True)
    text = source.read_text()
    include = '#include "generated.h"'
    dispatch = '  return dolrecomp_call(ctx, address);'
    if text.count(include) != 1 or text.count(dispatch) != 1:
        raise RuntimeError('Native service integration does not match pinned module glue')
    text = text.replace(include, include + '\n#include "native_services.h"')
    text = text.replace(dispatch, '''#if !defined(DOLRECOMP_ENABLE_REPLACEMENTS)
  if (strcmp(MODULE_GAME_ID, "GXXE01") == 0 && xd_native_service(ctx, address))
    return 1;
#endif
''' + dispatch)
    # Direct-call gates follow the descriptor tables and export macro.
    text = text.rstrip('\n') + '\n\n#include "direct_calls_module.h"\n'
    write_if_changed(destination / 'module_export.c', text)
    exports = source.parent / 'module.exports'
    if exports.is_file():
        version_script = exports.read_text()
        if version_script.count(EXPORT) != 1:
            raise RuntimeError('Direct-call export does not match pinned module exports')
        write_if_changed(destination / 'module.exports',
                         version_script.replace(EXPORT, EXPORT + '\n    xd_direct_calls;'))
    for name in HEADERS:
        header = ROOT / 'frontend' / name
        target = destination / name
        if not target.exists() or target.read_bytes() != header.read_bytes():
            shutil.copy2(header, target)


if __name__ == '__main__':
    prepare(*sys.argv[1:3])
    if len(sys.argv) > 3:
        prepare_cpu_header(sys.argv[3], sys.argv[2])
