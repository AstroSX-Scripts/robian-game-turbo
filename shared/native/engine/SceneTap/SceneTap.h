#pragma once
// SceneTap: the depth buffer and the picture without the HUD, copied out of
// the game's own frame for frame generation. See README.md in this directory.
#include <cstddef>
#include <cstdint>
#include <string>

struct AHardwareBuffer;

namespace rgt::scene_tap {

// On when the profile has VIRTUAL_FRAMEGEN_SCENE=true or the system property
// debug.rgt.scene_tap is 1. Read at launch: the hooks and the Vulkan device
// need it from the start.
bool wantedBy(const std::string& profile);
void configure(bool on);
bool enabled();

enum class Depth { Float32, Unorm24, Unorm16 };
enum class Color { Rgba8, Bgra8, Rgb10A2 };

// One captured frame. |buffer| is an AHARDWAREBUFFER_FORMAT_BLOB holding both
// pictures without padding between rows, top row first.
struct Frame {
    AHardwareBuffer* buffer = nullptr;
    int width = 0, height = 0;
    Depth depth = Depth::Float32;
    Color color = Color::Rgba8;
    size_t depthOffset = 0, colorOffset = 0, bytes = 0;
    uint64_t slot = 0;
};

// The capture that belongs to the game frame queued at |stampNs|
// (CLOCK_MONOTONIC). Call once per frame taken, in order, when the frame's
// fence has signaled: the copies are part of the same GPU work. The buffer is
// the caller's until release(). Copies are only made while someone asks.
bool acquire(int64_t stampNs, Frame& out);
void release(const Frame& frame);

// What a captured frame looks like, from a grid of its pixels read by the CPU.
struct Look {
    float lowest = 0, highest = 0;  // depth values, as the game stores them
    float cleared = 0;              // share of pixels at depth 0 or 1: sky, or nothing drawn
};
bool inspect(const Frame& frame, Look& out);

struct Stats {
    uint64_t presented = 0, captured = 0, noSlot = 0;
};
Stats takeStats();

// While one is alive on a thread, its Vulkan calls are the engine's own.
class Internal {
public:
    Internal();
    ~Internal();
    Internal(const Internal&) = delete;
    Internal& operator=(const Internal&) = delete;
};

}  // namespace rgt::scene_tap
