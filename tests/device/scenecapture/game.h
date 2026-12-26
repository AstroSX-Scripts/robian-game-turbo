#pragma once
// A small Vulkan "game" that draws the way GTA does: a scene with depth, the
// finished picture in one image, the HUD over it in a second pass with the
// scene's depth still attached, then a copy to the screen. Everything is
// clears of rectangles, so every pixel's depth and colour is known.
#include <vulkan/vulkan.h>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace scenecapture_test {

struct Rect {
    int x, y, width, height;
    float depth;
    uint32_t rgba;
};
// What frame |index| shows: boxes over the sky, then the HUD.
std::vector<Rect> sceneOf(int index, int width, int height);
std::vector<Rect> hudOf(int index, int width, int height);
constexpr uint32_t kSky = 0xFFC08040u;  // rgba, red in the low byte
// The pixel of |rects| over |clear|.
Rect at(const std::vector<Rect>& rects, int x, int y, float clearDepth, uint32_t clearColor);

class Game {
public:
    Game();
    ~Game();
    // |tapped|: calls go through SceneCapture's wrappers, as a hooked game's do.
    bool start(int width, int height, VkFormat depthFormat, bool tapped, std::string& error);
    enum Kind {
        Whole,
        Menu,         // one pass, no HUD pass
        Unpresented,  // recorded and submitted, never shown
        Uncopied,     // stops after the HUD
        Split,        // the HUD and the copy in a command buffer of their own
    };
    // Records and submits a frame and "presents" it.
    bool frame(int index, Kind kind, std::string& error);
    // A new swapchain and final image, as after a change of resolution.
    bool recreate(std::string& error);
    // Waits for a frame; its GPU time in milliseconds.
    double finish(int index);
    // The picture that went to the screen in the last frame.
    const std::vector<uint32_t>& screen();
    bool supported(VkFormat depthFormat) const;
    // What the scene's depth is cleared to: 0, or 1 as with smaller values nearer.
    float farthest = 0;
    static constexpr int kFrames = 3;  // in flight

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace scenecapture_test
