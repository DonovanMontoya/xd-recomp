#!/bin/sh
set -eu
cd "$(dirname "$0")"
export PATH="/opt/homebrew/bin:/usr/local/bin:$PATH"
if [ "$(uname -s)" != Darwin ]; then
    echo "Run this setup on your Mac."
    exit 1
fi
if ! xcrun --find clang >/dev/null 2>&1; then
    echo "Install Apple's Command Line Tools with xcode-select --install, then run setup again."
    exit 1
fi
if [ ! -x .cache/tools-venv/bin/python3 ]; then
    python3 -m venv .cache/tools-venv
fi
.cache/tools-venv/bin/python3 -m pip install 'cmake==4.4.4' ninja
if [ ! -f lib/ModernGekko/vendor/dolphin/Externals/SDL/SDL/CMakeLists.txt ]; then
    git submodule update --init --recursive --depth 1 --jobs 2
fi
if [ ! -f extracted/GXXE01/sys/main.dol ]; then
    xd_arch="$(uname -m)"
    xd_dtk="$PWD/extern/dtk/dtk-macos-$xd_arch"
    if [ ! -f "$xd_dtk" ]; then
        echo "Missing bundled extraction tool: $xd_dtk"
        exit 1
    fi
    case "$xd_arch" in
        arm64) xd_dtk_sha=5ba1fd76adf937847277a1ebe2238b698df0020c3dbbde23ecb126f00fb10353 ;;
        x86_64) xd_dtk_sha=84bcab745a070bb970cf4bc0d69ddce9f6a58d5de257999ccc8adfa1567d17c9 ;;
        *) echo "Unsupported Mac architecture: $xd_arch"; exit 1 ;;
    esac
    printf '%s  %s\n' "$xd_dtk_sha" "$xd_dtk" | shasum -a 256 -c -
    chmod +x "$xd_dtk"
    xd_disc="$PWD/iso/Pokemon XD - Gale of Darkness (USA).rvz"
    if [ ! -f "$xd_disc" ]; then
        xd_disc="$PWD/../Pokemon XD - Gale of Darkness (USA).rvz"
    fi
    if [ ! -f "$xd_disc" ]; then
        xd_disc="$HOME/Downloads/Pokemon XD - Gale of Darkness (USA).rvz"
    fi
    if [ ! -f "$xd_disc" ]; then
        xd_disc="$(osascript -e 'POSIX path of (choose file with prompt "Choose your Pokémon XD disc image")')"
    fi
    ./xd extract --disc "$xd_disc" --dtk "$xd_dtk"
fi
./xd --jobs 4 --opt 2 build
./xd probe
./xd app
open build/mac
echo "Built build/mac/Pokemon XD.app. Open it to play."
