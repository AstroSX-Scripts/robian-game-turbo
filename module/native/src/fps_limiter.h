#pragma once
#include <cstdint>
namespace rtx {
// The game's frame cap (GAME_FPS) in frames per second; 0 when uncapped.
double gameFrameLimitHz();
uint64_t frameIntervalNs();
}  // namespace rtx
