#!/bin/bash
set -eu
if [ "$(uname -s)" != Darwin ]; then
    echo 'Run this on the Mac after closing Pokemon XD.'
    exit 1
fi
if pgrep -x moderngekko-run >/dev/null; then
    echo 'Close Pokemon XD, then open this file again.'
    read -r -p 'Press Return to close this window. ' _
    exit 1
fi
python3 - <<'PY'
from pathlib import Path
import re
import shutil
from datetime import datetime
path = Path.home() / 'Library/Application Support/Pokemon XD Recomp/GameSettings/GXXE01.ini'
path.parent.mkdir(parents=True, exist_ok=True)
text = path.read_text() if path.exists() else ''
if path.exists():
    backup = path.with_name(path.name + '.backup-' + datetime.now().strftime('%Y%m%d-%H%M%S-%f'))
    shutil.copy2(path, backup)
    print('Original settings backed up to:', backup)
section = ''
lines = []
for line in text.splitlines():
    match = re.fullmatch(r'\s*\[([^]]+)\]\s*', line)
    if match:
        section = match[1]
    if section == 'Video_Settings' and re.match(r'\s*SafeTextureCacheColorSamples\s*=', line):
        continue
    lines.append(line)
# Repeated INI sections are merged by the runtime's INI loader.
lines += ['', '[Video_Settings]', '# XD updates font textures in place; hash the full texture.', 'SafeTextureCacheColorSamples = 0']
temporary = path.with_name(path.name + '.tmp')
temporary.write_text('\n'.join(lines) + '\n')
temporary.replace(path)
print('Enabled the standard Pokemon XD garbled-text workaround.')
print('Reopen Pokemon XD.app and check the New Story menu.')
PY
read -r -p 'Press Return to close this window. ' _
