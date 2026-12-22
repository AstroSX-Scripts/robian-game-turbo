#pragma once
// Switches for frame generation experiments. The app's frame generation test
// screen sets them live through applyConfigText (VIRTUAL_FRAMEGEN_SWITCH_*);
// a game starts with the defaults below. On the host the quality test reads
// them from the environment variables FGV2_<NAME> (FGV2_CAMEDGE=0).
#include <atomic>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <string>

namespace fgv2 {

struct Switches {
    // 1: the camera model (a homography fitted to the whole frame pair) steers
    // the search, the block decision and the final pass. 0: it is never used.
    int cameraModel = 1;
    // 1: at the screen edges during a turn, a block keeps a flow vector that
    // moves clearly unlike the camera model and matches closely in both
    // frames instead of taking the camera model.
    int cameraCandidate = 1;
    // 1: the 3x3 vector median keeps a block's own vector when that vector
    // matches clearly better than the median vector does at this block.
    int confidentMedian = 1;
    // 1: when too many blocks find no match (fast motion), only the tiles in
    // dense clusters of unmatched blocks show the nearer real frame. 0: the
    // whole frame shows the nearer real frame.
    int localHold = 1;
    // 1: the phase of each in-between frame comes from when it will be shown
    // and from the real pair's queue timestamps (phaseAt in Pacing.h).
    int realTime = 0;
    // 1: content a vector carries off screen takes one real frame alone. 0:
    // both frames are always blended.
    int oneSided = 1;
    // 1: the presenter takes a game frame before it has finished rendering
    // and makes its own GPU work wait for it, instead of waiting on the CPU.
    int gpuWait = 0;
    // 1: a brightness change of the whole picture is taken out before the
    // search, and tiles that change colour in place blend their two frames.
    // 0: fades are treated like motion that finds no match.
    int fades = 1;
};

namespace detail {
inline std::atomic<uint32_t>& bits() {
    static std::atomic<uint32_t> value{0b10101111};
    return value;
}
}  // namespace detail

inline Switches switches() {
    const uint32_t value = detail::bits().load(std::memory_order_relaxed);
    Switches s;
    s.cameraModel = value & 1;
    s.cameraCandidate = (value >> 1) & 1;
    s.confidentMedian = (value >> 2) & 1;
    s.localHold = (value >> 3) & 1;
    s.realTime = (value >> 4) & 1;
    s.oneSided = (value >> 5) & 1;
    s.gpuWait = (value >> 6) & 1;
    s.fades = (value >> 7) & 1;
    return s;
}

inline void setSwitches(const Switches& s) {
    const uint32_t value = uint32_t(s.cameraModel != 0) | uint32_t(s.cameraCandidate != 0) << 1 |
                           uint32_t(s.confidentMedian != 0) << 2 | uint32_t(s.localHold != 0) << 3 |
                           uint32_t(s.realTime != 0) << 4 | uint32_t(s.oneSided != 0) << 5 |
                           uint32_t(s.gpuWait != 0) << 6 |
                           uint32_t(s.fades != 0) << 7;
    detail::bits().store(value, std::memory_order_relaxed);
}

#ifndef __ANDROID__
namespace detail {
inline int readSwitch(const char* name, int fallback) {
    std::string key = std::string("FGV2_") + name;
    for (char& c : key) c = char(std::toupper(static_cast<unsigned char>(c)));
    const char* text = std::getenv(key.c_str());
    if (!text || !*text) return fallback;
    char* end = nullptr;
    const long parsed = std::strtol(text, &end, 10);
    return end == text ? fallback : int(parsed);
}
}  // namespace detail
#endif

inline void refreshSwitches() {
#ifndef __ANDROID__
    static bool read = false;
    if (read) return;
    read = true;
    Switches s;
    s.cameraModel = detail::readSwitch("cammodel", s.cameraModel);
    s.cameraCandidate = detail::readSwitch("camedge", s.cameraCandidate);
    s.confidentMedian = detail::readSwitch("median", s.confidentMedian);
    s.localHold = detail::readSwitch("localhold", s.localHold);
    s.realTime = detail::readSwitch("realt", s.realTime);
    s.oneSided = detail::readSwitch("oneside", s.oneSided);
    s.gpuWait = detail::readSwitch("gpuwait", s.gpuWait);
    s.fades = detail::readSwitch("fades", s.fades);
    setSwitches(s);
#endif
}

}  // namespace fgv2
