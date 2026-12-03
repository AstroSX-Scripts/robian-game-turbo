#include "../../main/cpp/MotionBlur/FrameRateLimits.h"
#include <cassert>
#include <limits>
using namespace virtual_blur;
int main() {
    const auto game = frameRatePeriod(30.f);
    const auto display120 = frameRatePeriod(frameGenDisplayCeiling(120.f, 120.f));
    const auto display60 = frameRatePeriod(frameGenDisplayCeiling(60.f, 120.f));
    assert(frameGenLimitedCount(game, display120, 4) == 4);
    assert(frameGenLimitedCount(game, display60, 4) == 2);
    assert(frameGenLimitedCount(game, display120, 2) == 2);
    assert(frameGenLimitedCount(frameRatePeriod(120.f), display60, 4) == 1);
    assert(frameGenLimitedCount(frameRatePeriod(24.f), display60, 4) == 2);
    assert(frameGenDisplayCeiling(224.f, 120.f) == 120.f);
    assert(frameGenDisplayCeiling(0.f, 120.f) == 120.f);
    assert(frameGenDisplayCeiling(60.f, 0.f) == 60.f);
    assert(frameRatePeriod(0.f) == 0);
    assert(frameRatePeriod(std::numeric_limits<float>::infinity()) == 0);
    assert(frameGenOutputSlotAllowed(0, 1, display60));
    assert(!frameGenOutputSlotAllowed(100, 100 + display120, display60));
    assert(frameGenOutputSlotAllowed(100, 100 + display60 - 1, display60));
    assert(!frameGenOutputSlotAllowed(100, 99, display60));
}
