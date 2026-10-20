#!/bin/bash
set -eu
export PATH="/opt/homebrew/bin:/usr/local/bin:$PATH"
xd_dir="$(CDPATH= cd "$(dirname "$0")" && pwd)"
xd_status=0
if [ -f "$xd_dir/install_mac.py" ]; then
    python3 "$xd_dir/install_mac.py" --repair-text "$@" || xd_status=$?
elif [ -f "$xd_dir/payload/scripts/install_mac.py" ]; then
    python3 "$xd_dir/payload/scripts/install_mac.py" --payload "$xd_dir/payload" --repair-text "$@" || xd_status=$?
else
    echo 'Missing source installer; obtain the complete source update.'
    xd_status=1
fi
read -r -p 'Press Return to close. ' _ || true
exit "$xd_status"
