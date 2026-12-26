#pragma once
// SceneCapture: the depth buffer and the picture without the HUD, copied out of
// the game's own frame for frame generation. See README.md in this directory.
#include <cstddef>
#include <cstdint>
#include <string>

struct AHardwareBuffer;

namespace robian::scene_capture {

// On when the profile has VIRTUAL_FRAMEGEN_SCENE=true or the system property
// debug.robian.scene_capture is 1. Read at launch: the hooks and the Vulkan device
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
    // The depth the game clears to: 0 when larger values are nearer, 1 when
    // smaller ones are. Below 0: not seen.
    float farthest = -1;
    uint64_t slot = 0;
};

// The capture that belongs to the game frame queued at |stampNs|
// (CLOCK_MONOTONIC). Call once per frame taken, in order, when the frame's
// fence has signaled: the copies are part of the same GPU work. The buffer is
// the caller's until release(). Copies are only made while someone asks.
bool acquire(int64_t stampNs, Frame& out);
void release(const Frame& frame);

struct Stats {
    uint64_t presented = 0, captured = 0;
    uint64_t noSlot = 0;  // every buffer was in use
    uint64_t apart = 0;   // the frame was recorded across command buffers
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

}  // namespace robian::scene_capture
