#!/bin/sh
# Usage: tests/ingame/run.sh STATE LOG
# Boots a saved state with every gameplay option on, under Xvfb :105 with lavapipe.
# Drive it with tests/ingame/control.py. Work files go to build/gameplay.
cd "$(dirname "$0")/../.."
export DISPLAY=:105 VK_DRIVER_FILES=/usr/share/vulkan/icd.d/lvp_icd.json
export XD_WIDESCREEN=0 XD_60FPS=0 XD_LIVE_DIR=$PWD/build/gameplay/Live
export XD_CatchRate=3 XD_SnagRetry=1 XD_PurifySpeed=2 XD_HmForget=1 XD_ExpRate=2 XD_ExpShare=1
export XD_InfiniteItems=1 XD_KeepMoney=1 XD_NoSpotEncounters=1 XD_WalkThroughWalls=1
mkdir -p build/gameplay/Live; rm -rf build/gameplay/control; mkdir -p build/gameplay/control
exec nice -n 10 lib/ModernGekko/build/moderngekko-run --game extracted/GXXE01 --module build/module/gGXXE01_recomp.so \
  --user-dir build/enhancements/user --graphics Vulkan --no-mods --title "XD gameplay test" \
  --mods lib/ModernGekko/build/xd-camera.so --automation-dir build/gameplay/control --load-state "$1" > "$2" 2>&1
