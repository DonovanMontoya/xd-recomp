#!/bin/sh
set -eu
cd "$(dirname "$0")"
if ! command -v python3 >/dev/null 2>&1; then
    echo 'Install Python 3.11 or newer from your package manager, then run this again.'
    exit 1
fi
exec python3 scripts/setup.py "$@"
