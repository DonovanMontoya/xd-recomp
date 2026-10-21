#!/bin/sh
set -eu
cd "$(dirname "$0")"
export PATH="/opt/homebrew/bin:/usr/local/bin:$PATH"
if ! command -v python3 >/dev/null 2>&1; then
    echo 'Install Python 3.11 or newer from python.org, then open Setup Mac.command again.'
    read -r _ || true
    exit 1
fi
python3 scripts/setup.py || { echo 'Setup stopped. Read the error above.'; read -r _ || true; exit 1; }
