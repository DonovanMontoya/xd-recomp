#!/bin/bash
set -eu
export PATH="/opt/homebrew/bin:/usr/local/bin:$PATH"
xd_update_dir="$(CDPATH= cd "$(dirname "$0")" && pwd)"
if [ "$(uname -s)" != Darwin ]; then
    echo 'Run this updater on your Mac.'
    exit 1
fi
if pgrep -x moderngekko-run >/dev/null || pgrep -x xd-settings >/dev/null; then
    echo 'Close Pokemon XD and its settings window, then run this updater again.'
    read -r -p 'Press Return to close. ' _
    exit 1
fi
# Select the actual app rather than guessing which project folder was updated.
xd_selected_app="$(osascript -e 'POSIX path of (choose file of type {"com.apple.application-bundle"} with prompt "Choose the Pokemon XD.app inside build/mac to update")')"
xd_selected_app="${xd_selected_app%/}"
xd_project="$(CDPATH= cd "$(dirname "$xd_selected_app")/../.." && pwd)"
if [ ! -f "$xd_project/scripts/xd.py" ] || [ ! -f "$xd_project/extracted/GXXE01/sys/main.dol" ]; then
    echo 'That folder does not contain the existing XD build.'
    exit 1
fi
cd "$xd_project"
if [ "$xd_selected_app" != "$PWD/build/mac/Pokemon XD.app" ]; then
    echo 'Select Pokemon XD.app inside the project build/mac folder.'
    exit 1
fi
echo "Updating this app: $xd_selected_app"
xd_backup="$PWD/build/settings-update-backup/$(date +%Y%m%d-%H%M%S)-$$"
mkdir -p "$xd_backup/scripts"
cp scripts/xd.py scripts/package_mac.py "$xd_backup/scripts/"
if [ -d frontend ]; then cp -R frontend "$xd_backup/"; fi
mkdir -p frontend
cp "$xd_update_dir/payload/frontend/"* frontend/
cp "$xd_update_dir/payload/scripts/xd.py" scripts/xd.py
cp "$xd_update_dir/payload/scripts/package_mac.py" scripts/package_mac.py
# Reuse the existing native game module; only build the runtime/settings targets.
./xd runtime
xd_expected_version='XD Settings 0.6.0'
xd_built_version="$(lib/ModernGekko/build/xd-settings --version)"
if [ "$xd_built_version" != "$xd_expected_version" ]; then
    echo "The build produced an older launcher: $xd_built_version"
    echo "Expected: $xd_expected_version. The existing app has not been replaced."
    exit 1
fi
xd_app="$PWD/build/mac/Pokemon XD.app"
xd_moved_app=false
if [ -d "$xd_app" ]; then
    mv "$xd_app" "$xd_backup/Pokemon XD.app"
    xd_moved_app=true
fi
if ! ./xd app; then
    if [ -d "$xd_app" ]; then mv "$xd_app" "$xd_backup/Incomplete Pokemon XD.app"; fi
    if [ "$xd_moved_app" = true ]; then mv "$xd_backup/Pokemon XD.app" "$xd_app"; fi
    echo 'Packaging failed; the previous application has been restored.'
    exit 1
fi
xd_installed_version="$("$xd_app/Contents/MacOS/xd-settings" --version)"
if [ "$xd_installed_version" != "$xd_expected_version" ]; then
    mv "$xd_app" "$xd_backup/Unverified Pokemon XD.app"
    if [ "$xd_moved_app" = true ]; then mv "$xd_backup/Pokemon XD.app" "$xd_app"; fi
    echo 'Installed launcher verification failed; the previous app has been restored.' 
    exit 1
fi
open -n "$xd_app"
echo "Updated app: $xd_app"
echo "Previous app and source files: $xd_backup"
echo 'The updated app is open. Its header must say Settings 0.6.0 with a silver panel and left sidebar.'
read -r -p 'Press Return to close. ' _
