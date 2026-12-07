#include "../../../../../../shared/native/engine/MotionBlur/FrameRateLimits.h"
#include <cassert>
#include <limits>
using namespace virtual_blur;
int main() {
    assert(displayCeiling(224.f, 120.f) == 120.f);
    assert(displayCeiling(0.f, 120.f) == 120.f);
    assert(displayCeiling(60.f, 0.f) == 60.f);
    assert(frameRatePeriod(0.f) == 0);
    assert(frameRatePeriod(60.f) == 16666667);
    assert(frameRatePeriod(std::numeric_limits<float>::infinity()) == 0);
}
