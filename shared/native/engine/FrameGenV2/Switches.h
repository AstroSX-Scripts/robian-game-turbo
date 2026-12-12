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
    // 1: at the screen edges during a turn, a block keeps a flow vector that
    // moves clearly unlike the camera model and matches closely in both
    // frames (an object on its own path) instead of taking the camera model.
    // 0: a block the camera carries off screen always takes the camera model.
    // Measured on the host quality test: no scene lost more than 0.01 dB.
    int cameraCandidate = 1;
    // 1: the 3x3 vector median keeps a block's own vector when that vector
    // matches clearly better than the median vector does at this block (a
    // small object covering a minority of the 3x3 cells). 0: plain median.
    // Host quality test: straight-line square +0.42 dB, 20 random shapes
    // +0.4 to +0.9 dB, fast pan -0.05 dB at most.
    int confidentMedian = 1;
    // 1: when too many blocks find no match (fast motion), only the tiles in
    // dense clusters of unmatched blocks show the nearer real frame; the rest
    // of the frame is still interpolated. Scene cuts still hold the whole
    // frame. 0: the whole frame shows the nearer real frame. Host quality
    // test: no change where the camera model already skips the hold; with
    // the hold forced, a pan with grain over 45% of the frame keeps its
    // moving object interpolated (object PSNR 20.6 to 34.1 dB).
    int localHold = 1;
    // 1: the phase of each in-between frame comes from when it will be shown
    // (after vsync alignment) and from the real pair's queue timestamps, so a
    // pair that spans skipped game frames keeps the content's own speed
    // (phaseAt in Pacing.h). 0: phases are spread evenly, phase / phases.
    // Off until it is checked on the device: the host test has no display
    // timing, only the pacing unit test covers it.
    int realTime = 0;
    // 1: in-between frames come from Qualcomm's GL_QCOM_frame_extrapolation
    // (ExtrapolateTex2DQCOM with a negative scale, which aims between the two
    // real frames) instead of our motion search and shaders, where the GPU
    // offers it. The driver's own algorithm decides the quality; the point is
    // to compare its GPU ms and look with ours on the phone. 0: our shaders.
    // Off until it is checked on the device: the host has no such extension.
    int hardwareFrames = 0;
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
    s.hardwareFrames = detail::readSwitch("hwframes", defaults.hardwareFrames);
}

}  // namespace fgv2
