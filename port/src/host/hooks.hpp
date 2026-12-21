// Play options implemented as guest hooks (port/hooks.txt, port/src/host/hooks.cpp).
// Every option defaults off; with an option off its hook calls the original
// guest function unchanged.
#pragma once

namespace xdh {

// Text speed: 0 normal, 1 fast (dialogue advances 3 frames' worth of text per
// frame, as the recomp's TextSpeed=1). XD_TEXT_SPEED=fast sets 1 at startup.
void hooks_set_text_speed(int speed);

// Battle speed: 1 (off), 1.5 or 2. Battle-flow waits last ceil(frames / factor)
// frames, as the recomp's BattleSpeed waits. XD_BATTLE_SPEED=1.5|2 at startup.
void hooks_set_battle_speed(float factor);

} // namespace xdh
