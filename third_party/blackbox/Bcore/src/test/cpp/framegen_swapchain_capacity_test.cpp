#include "../../main/cpp/MotionBlur/FrameGenerationTiming.h"
#include <cassert>

int main() {
    using virtual_blur::frameGenSpareImages;
    // The app changes the multiplier after creating its swapchain at x2 or off.
    for (int initialMultiplier : {0, 2}) {
        assert(frameGenSpareImages(120, 30, initialMultiplier) == 3);
        assert(frameGenSpareImages(240, 30, initialMultiplier) == 7);
        assert(frameGenSpareImages(120, 15, initialMultiplier) == 7);
        assert(frameGenSpareImages(120, 0, initialMultiplier) == 3);
    }
    assert(frameGenSpareImages(0, 0, 8) == 7);
    assert(frameGenSpareImages(240, 1, 2) == 15);
}
