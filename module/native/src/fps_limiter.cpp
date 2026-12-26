#include "fps_limiter.h"
#include "settings.h"
#include <cmath>

// The cap itself is applied by the shared engine (native presentation) and by
// the Java UI frame limiter; this only turns the profile into numbers.
namespace game_module {
double gameFrameLimitHz() {
    const int32_t limit = settings().gameFps;
    return limit > 0 ? double(limit) : 0.0;
}
uint64_t frameIntervalNs() {
    const double limit = gameFrameLimitHz();
    return limit > 0 ? uint64_t(std::ceil(1000000000.0 / limit)) : 0;
}
}  // namespace game_module
