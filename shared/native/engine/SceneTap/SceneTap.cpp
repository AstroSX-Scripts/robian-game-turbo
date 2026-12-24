// SceneTap's switch, and a look at what it captured (see SceneTap.h).
#include "SceneTap.h"
#include <dlfcn.h>
#include <algorithm>
#include <atomic>
#include <cstring>
#include <sstream>
#ifdef __ANDROID__
#include <sys/system_properties.h>
#endif

namespace rgt::scene_tap {
namespace {
std::atomic<bool> gEnabled{false};
}

bool wantedBy(const std::string& profile) {
#ifdef __ANDROID__
    char property[PROP_VALUE_MAX] = {};
    if (__system_property_get("debug.rgt.scene_tap", property) > 0 && property[0] == '1') return true;
#endif
    std::istringstream lines(profile);
    std::string line;
    bool on = false;
    while (std::getline(lines, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.compare(0, 23, "VIRTUAL_FRAMEGEN_SCENE=") == 0) on = line.compare(23, std::string::npos, "true") == 0;
    }
    return on;
}
void configure(bool on) { gEnabled = on; }
bool enabled() { return gEnabled.load(std::memory_order_relaxed); }

bool inspect(const Frame& frame, Look& out) {
    // API 26, resolved at run time.
    using Lock = int (*)(AHardwareBuffer*, uint64_t, int32_t, const void*, void**);
    using Unlock = int (*)(AHardwareBuffer*, int32_t*);
    static void* library = dlopen("libnativewindow.so", RTLD_NOW | RTLD_LOCAL);
    static const auto lock = library ? reinterpret_cast<Lock>(dlsym(library, "AHardwareBuffer_lock")) : nullptr;
    static const auto unlock = library ? reinterpret_cast<Unlock>(dlsym(library, "AHardwareBuffer_unlock")) : nullptr;
    void* data = nullptr;
    constexpr uint64_t kCpuReadRarely = 2;
    if (!frame.buffer || !lock || !unlock || lock(frame.buffer, kCpuReadRarely, -1, nullptr, &data) != 0 || !data) return false;
    const auto* depth = static_cast<const unsigned char*>(data) + frame.depthOffset;
    constexpr int kColumns = 32, kRows = 18;
    float lowest = 1.f, highest = 0.f;
    int cleared = 0;
    for (int i = 0; i < kColumns * kRows; ++i) {
        const size_t x = size_t(i % kColumns * 2 + 1) * size_t(frame.width) / (kColumns * 2);
        const size_t y = size_t(i / kColumns * 2 + 1) * size_t(frame.height) / (kRows * 2);
        const size_t pixel = y * size_t(frame.width) + x;
        float value = 0.f;
        if (frame.depth == Depth::Float32) std::memcpy(&value, depth + pixel * 4, 4);
        else if (frame.depth == Depth::Unorm24) {
            uint32_t bits;
            std::memcpy(&bits, depth + pixel * 4, 4);
            value = float(bits & 0xFFFFFFu) / 16777215.f;
        } else {
            uint16_t bits;
            std::memcpy(&bits, depth + pixel * 2, 2);
            value = float(bits) / 65535.f;
        }
        lowest = std::min(lowest, value);
        highest = std::max(highest, value);
        if (value <= 0.f || value >= 1.f) ++cleared;
    }
    unlock(frame.buffer, nullptr);
    out = {lowest, highest, float(cleared) / float(kColumns * kRows)};
    return true;
}

}  // namespace rgt::scene_tap
