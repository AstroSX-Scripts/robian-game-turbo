#pragma once
// Debug switches for frame generation experiments, so each change can be
// compared on the device without a rebuild. On Android each switch is the
// system property debug.rgt.fgv2.<name> (adb shell setprop
// debug.rgt.fgv2.camedge 0); on the host it is the environment variable
// FGV2_<NAME> (FGV2_CAMEDGE=0). An unset or empty switch keeps its default.
// They are read again every kRefreshFrames real frames, so a change applies
// to a running game within a second or two.
#include <cctype>
#include <cstdlib>
#include <string>
#ifdef __ANDROID__
#include <sys/system_properties.h>
#endif

namespace fgv2 {

struct Switches {
    // 1: the camera model is one candidate among the others in the per-block
    // decision: flow candidates are scored first and win ties, and the camera
    // shortcut at the screen edges applies only when no flow candidate
    // explains the block in both frames. 0: the camera model is scored first
    // and a block it carries off screen takes it before any flow candidate.
    int cameraCandidate = 0;
    // 1: the 3x3 vector median keeps a block's own vector when that vector
    // matches clearly better than the median vector does at this block (a
    // small object covering a minority of the 3x3 cells). 0: plain median.
    int confidentMedian = 0;
    // 1: when too many blocks find no match (fast motion), only the tiles in
    // dense clusters of unmatched blocks show the nearer real frame; the rest
    // of the frame is still interpolated. Scene cuts still hold the whole
    // frame. 0: the whole frame shows the nearer real frame.
    int localHold = 0;
    // 1: the phase of each in-between frame comes from when it will be shown
    // (after vsync alignment) and from the real pair's queue timestamps, so a
    // pair that spans skipped game frames keeps the content's own speed
    // (phaseAt in Pacing.h). 0: phases are spread evenly, phase / phases.
    int realTime = 0;
};

namespace detail {
inline int readSwitch(const char* name, int fallback) {
#ifdef __ANDROID__
    const std::string key = std::string("debug.rgt.fgv2.") + name;
    char value[PROP_VALUE_MAX] = {};
    if (__system_property_get(key.c_str(), value) <= 0) return fallback;
    const char* text = value;
#else
    std::string key = std::string("FGV2_") + name;
    for (char& c : key) c = char(std::toupper(static_cast<unsigned char>(c)));
    const char* text = std::getenv(key.c_str());
    if (!text || !*text) return fallback;
#endif
    char* end = nullptr;
    const long parsed = std::strtol(text, &end, 10);
    return end == text ? fallback : int(parsed);
}
inline Switches& storage() {
    static Switches switches;
    return switches;
}
}  // namespace detail

constexpr int kRefreshFrames = 60;

// Current switches (presenter thread only).
inline const Switches& switches() { return detail::storage(); }

// Reads the switches again on the first call and every kRefreshFrames calls.
// Call once per real frame on the presenter thread.
inline void refreshSwitches() {
    static int countdown = 0;
    if (countdown-- > 0) return;
    countdown = kRefreshFrames - 1;
    const Switches defaults;
    Switches& s = detail::storage();
    s.cameraCandidate = detail::readSwitch("camedge", defaults.cameraCandidate);
    s.confidentMedian = detail::readSwitch("median", defaults.confidentMedian);
    s.localHold = detail::readSwitch("localhold", defaults.localHold);
    s.realTime = detail::readSwitch("realt", defaults.realTime);
}

}  // namespace fgv2
