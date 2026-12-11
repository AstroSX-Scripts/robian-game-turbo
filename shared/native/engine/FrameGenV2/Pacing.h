#pragma once
// Output pacing of Frame Generation v2 (pure functions, host-testable).
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace fgv2 {

struct PhasePlan {
    int phases;      // frames shown per real frame, the real one included
    int64_t stepNs;  // spacing of those frames on the display, 0 = present at once
};

// The game's frame rate comes first: it is never paced to the display. Every
// real frame gets the full multiplier, spread evenly over the game's own
// frame period (or its frame cap, when that is longer). Frames the display
// cannot show are dropped by the compositor, never held back from the game.
inline PhasePlan planPhases(int multiplier, double periodNs, int64_t sourceCapNs, bool canInterpolate) {
    const int requested = std::max(1, multiplier);
    if (requested <= 1 || !canInterpolate) return {1, 0};
    const double source = std::max(periodNs, double(std::max<int64_t>(0, sourceCapNs)));
    return {requested, source > 0.0 ? int64_t(source / requested) : 0};
}

// Generated frames per real frame that the presenter can keep up with.
// Skipped real frames mean the next pair spans several game frames, whose
// motion is too large to interpolate cleanly. A single skip is often only
// uneven game frame timing, so the budget drops by one only when kDropSkips
// of the last kWindow real frames were skipped. It never drops below x2
// (with frame generation on, x1 would generate nothing) and climbs back by
// one after `recovery` frames without a skip, up to the requested phases.
// A drop soon after a raise (within kSettle frames) means the raise did not
// hold: the wait before the next raise doubles, up to kMaxRecovery, so the
// level settles instead of swinging (each change of cadence reads as a
// stutter). kCalm frames without a drop reset the wait.
struct PhaseBudget {
    static constexpr int kWindow = 30;
    static constexpr int kDropSkips = 3;
    static constexpr int kRecovery = 20;
    static constexpr int kMaxRecovery = 160;
    static constexpr int kSettle = 60;
    static constexpr int kCalm = 300;
    int budget = 0, requested = 0, clean = 0;
    int recovery = kRecovery, sinceRaise = kSettle, sinceDrop = kCalm;
    uint32_t history = 0;  // one bit per real frame: 1 = frames were skipped before it

    int update(int phases, int skipped) {
        if (phases != requested) {
            requested = phases;
            budget = phases;
            clean = 0;
            history = 0;
            recovery = kRecovery;
            sinceRaise = kSettle;
            sinceDrop = kCalm;
        }
        const int floor = std::min(2, requested);
        sinceRaise = std::min(sinceRaise + 1, kSettle);
        sinceDrop = std::min(sinceDrop + 1, kCalm);
        if (sinceDrop >= kCalm) recovery = kRecovery;
        history = ((history << 1) | (skipped > 0 ? 1u : 0u)) & ((1u << kWindow) - 1u);
        if (__builtin_popcount(history) >= kDropSkips) {
            if (budget > floor) {
                --budget;
                if (sinceRaise < kSettle) recovery = std::min(recovery * 2, kMaxRecovery);
                sinceDrop = 0;
            }
            history = 0;
            clean = 0;
        } else if (skipped > 0) {
            clean = 0;
        } else if (budget < requested && ++clean >= recovery) {
            ++budget;
            clean = 0;
            sinceRaise = 0;
        }
        return std::clamp(budget, floor, requested);
    }
};

// Size the in-between frames are composed at before the compositor-free
// upscale to the window. The per-pixel pass is the bulk of a generated
// frame's GPU time, and the game shares that GPU: at 2376x1080 each
// generated frame cost the game about 15 ms (Minecraft through Starling: 30
// real frames a second at x1, 20 at x2, 6.6 at x8). Above kComposePixels the
// pass runs at that many pixels, same aspect; the real frames keep full size.
constexpr double kComposePixels = 1.3e6;

struct Size {
    int width, height;
};

inline Size composeSize(int width, int height, double limit = kComposePixels) {
    const double pixels = double(width) * double(height);
    if (width <= 0 || height <= 0 || limit <= 0.0 || pixels <= limit) return {width, height};
    const double scale = std::sqrt(limit / pixels);
    return {std::max(1, int(std::lround(width * scale))), std::max(1, int(std::lround(height * scale)))};
}

// Frame generation modes, chosen in the app and changed while a game runs.
//  * Quality: in-between frames composed at up to kComposePixels.
//  * Balanced, Performance: composed at fewer pixels, for less GPU time per
//    in-between frame (and some detail lost in motion).
//  * Game first: GameFirst below keeps the game's own frame rate.
enum Mode { kModeQuality = 0, kModeBalanced = 1, kModePerformance = 2, kModeGameFirst = 3, kModes };

// Game first composes at these pixel counts, one step at a time.
constexpr double kGameFirstPixels[] = {1.3e6, 0.9e6, 0.6e6, 0.4e6};
constexpr int kGameFirstPixelSteps = int(sizeof(kGameFirstPixels) / sizeof(kGameFirstPixels[0]));

inline double modePixels(int mode, int gameFirstStep) {
    switch (mode) {
        case kModeBalanced: return 0.9e6;
        case kModePerformance: return 0.5e6;
        case kModeGameFirst: return kGameFirstPixels[std::clamp(gameFirstStep, 0, kGameFirstPixelSteps - 1)];
        default: return kComposePixels;
    }
}

// Game first: keeps the game running at the rate it has without frame
// generation. In-between frames share the GPU with the game; at render
// distance 32 Minecraft (Vulkan) went from 60 to 30 real frames a second at
// x2 and lost more at x8, which then looked less smooth than no generation.
//  * Baseline: for kProbeFrames real frames generation pauses and the game's
//    own frame period is measured (the first kProbeSettle frames are not
//    counted, while the game speeds up and the smoothed period follows it:
//    a quarter per frame, so 3% of the old period is left after 12). This
//    runs when the mode starts and again every kReprobeFrames real frames,
//    as the scene changes the game's own rate.
//  * Every kCheckFrames real frames the game's frame period over those
//    frames is compared with the baseline. More than kSlowdown slower takes
//    one step down: in-between frames composed at fewer pixels
//    (kGameFirstPixels), then fewer in-between frames, never below x2.
//    Within kRoom of the baseline for `raiseChecks` checks in a row takes one
//    step back up. A step down at the first check after a step up doubles
//    `raiseChecks` (up to kMaxRaiseChecks), so the level settles instead of
//    swinging; kCalmChecks checks without a step down reset it.
struct GameFirst {
    static constexpr int kProbeFrames = 30;
    static constexpr int kProbeSettle = 12;
    static constexpr int kReprobeFrames = 1800;
    static constexpr int kCheckFrames = 30;
    static constexpr double kSlowdown = 1.08;
    static constexpr double kRoom = 1.03;
    static constexpr int kRaiseChecks = 3;
    static constexpr int kMaxRaiseChecks = 24;
    static constexpr int kCalmChecks = 20;

    struct Plan {
        int phases;       // phases to draw for this real frame (1 while probing)
        int pixelStep;    // index into kGameFirstPixels
    };

    int step = 0;              // 0 = full quality; higher = cheaper
    int probeLeft = 0;         // real frames of the probe still to run
    int sinceProbe = 0;        // real frames since the last probe ended
    double baseline = 0.0;     // the game's own frame period, 0 = not measured
    double probeSum = 0.0;
    int probeCount = 0;
    double windowSum = 0.0;
    int windowCount = 0;
    int good = 0;              // checks in a row within kRoom
    int raiseChecks = kRaiseChecks;
    bool justRaised = false;
    int calm = 0;
    int stepsDown = 0, stepsUp = 0, probes = 0;  // diagnostics
    bool started = false;

    void reset() { *this = GameFirst{}; }

    // Highest step: the pixel steps, then one in-between frame fewer per
    // step down to x2.
    static int maxStep(int wanted) { return kGameFirstPixelSteps - 1 + std::max(0, wanted - 2); }

    static Plan planFor(int step, int wanted) {
        const int pixelStep = std::min(step, kGameFirstPixelSteps - 1);
        const int fewer = std::max(0, step - (kGameFirstPixelSteps - 1));
        return {std::max(std::min(2, wanted), wanted - fewer), pixelStep};
    }

    // Once per real frame. |wanted| is the phases the other limits allow
    // (> 1), |periodNs| the game's own frame period, smoothed.
    Plan update(int wanted, double periodNs) {
        if (!started) {
            started = true;
            probeLeft = kProbeFrames;
        }
        step = std::min(step, maxStep(wanted));
        if (probeLeft == 0 && ++sinceProbe >= kReprobeFrames) probeLeft = kProbeFrames;
        if (probeLeft > 0) {
            const int index = kProbeFrames - probeLeft;
            if (index >= kProbeSettle && periodNs > 0.0) {
                probeSum += periodNs;
                ++probeCount;
            }
            if (--probeLeft == 0) {
                if (probeCount > 0) baseline = probeSum / probeCount;
                probeSum = 0.0;
                probeCount = 0;
                sinceProbe = 0;
                windowSum = 0.0;
                windowCount = 0;
                ++probes;
            }
            return {1, std::min(step, kGameFirstPixelSteps - 1)};
        }
        if (periodNs > 0.0) {
            windowSum += periodNs;
            ++windowCount;
        }
        if (windowCount >= kCheckFrames) {
            const double period = windowSum / windowCount;
            windowSum = 0.0;
            windowCount = 0;
            if (baseline > 0.0 && period > baseline * kSlowdown) {
                if (step < maxStep(wanted)) {
                    ++step;
                    ++stepsDown;
                    if (justRaised) raiseChecks = std::min(raiseChecks * 2, kMaxRaiseChecks);
                }
                good = 0;
                calm = 0;
            } else {
                if (++calm >= kCalmChecks) raiseChecks = kRaiseChecks;
                if (baseline > 0.0 && period <= baseline * kRoom && step > 0 && ++good >= raiseChecks) {
                    --step;
                    ++stepsUp;
                    good = 0;
                    justRaised = true;
                    return planFor(step, wanted);
                }
                if (baseline > 0.0 && period > baseline * kRoom) good = 0;
            }
            justRaised = false;
        }
        return planFor(step, wanted);
    }
};

// Phases per real frame that keep the game's frames plus the in-between
// frames within capFps (0 = no cap): the game's own rate always comes first,
// the in-between frames fill what is left. A game at 60 fps under a 120 cap
// gets x2, at 32 fps x3, at 120 fps or more none. Up to kCapSlack over the cap
// is allowed: a game at 60 fps runs at 61-63 between frames, which counted as
// over 120 with x2 and turned generation off, and it stayed off until the game
// fell below 57 fps (Minecraft through Starling: 60 fps, 9 generated). The
// count changes only once the rate is past a boundary by kCapHysteresis of a
// phase, so a game hovering at one does not switch cadence back and forth.
constexpr double kCapSlack = 1.05;
constexpr double kCapHysteresis = 0.06;
inline int capPhases(int previous, float capFps, double periodNs) {
    if (capFps <= 0.f || periodNs <= 0.0) return 0;
    const double raw = double(capFps) * periodNs / 1e9 * kCapSlack;  // frames that fit per real frame
    const int phases = std::max(1, int(std::floor(raw + 1e-9)));
    if (previous > 0 && phases != previous && std::fabs(raw - double(std::max(phases, previous))) < kCapHysteresis)
        return previous;
    return phases;
}

// Keeps frame generation from slowing the game it runs over. In-between
// frames share the GPU with the game; when the output cap lets more of them
// in as the game slows down, they can slow it further, and so on: Minecraft
// through Starling went from 58 to 8 real frames a second at x8, shown as
// 60-90 frames a second that moved like 8. Each time the phases rise, the
// game's frame period before the rise is kept; if, kSettle real frames on,
// the game is more than kSlowdown slower, the rise is undone and not tried
// again for `hold` real frames, which doubles each time a retry fails.
struct LoadGuard {
    static constexpr int kSettle = 30;
    static constexpr double kSlowdown = 1.2;
    static constexpr int kHold = 600;
    static constexpr int kMaxHold = 4800;
    int limit = 0;        // most phases allowed while held, 0 = none
    int held = 0;         // real frames left in the hold
    int hold = kHold;     // length of the next hold
    int current = 0;      // phases last returned
    int lower = 0;        // phases before the rise being watched, 0 = none
    double before = 0.0;  // game frame period before that rise
    int since = 0;        // real frames since that rise
    int trips = 0;        // rises undone so far

    int update(int wanted, double periodNs) {
        if (held > 0 && --held == 0) limit = 0;
        int phases = limit > 0 ? std::min(wanted, limit) : wanted;
        if (current > 0 && phases > current) {
            lower = current;
            before = periodNs;
            since = 0;
        } else if (lower > 0 && phases <= lower) {
            lower = 0;  // came back down on its own
        }
        if (lower > 0 && ++since >= kSettle) {
            if (before > 0.0 && periodNs > before * kSlowdown) {
                limit = lower;
                ++trips;
                held = hold;
                hold = std::min(hold * 2, kMaxHold);
                phases = std::min(wanted, limit);
            } else {
                hold = kHold;
            }
            lower = 0;
        }
        current = phases;
        return phases;
    }
};

// The display refresh a present should land on: the vsync nearest |desired|
// on the grid refNs + k * periodNs, and a later one than the previous
// present's target, so two frames never land on one refresh (one of them
// would be dropped). A previous target more than two refreshes ahead is not
// chained to, so delays cannot pile up. Returns 0 without a grid. The caller
// asks for half a refresh before the target so jitter cannot push it late.
inline int64_t vsyncTarget(int64_t desired, int64_t refNs, int64_t periodNs, int64_t lastTarget) {
    if (refNs <= 0 || periodNs <= 0) return 0;
    const int64_t slots = int64_t(std::llround(double(desired - refNs) / double(periodNs)));
    int64_t target = refNs + slots * periodNs;
    if (lastTarget > 0 && target <= lastTarget && lastTarget - desired < 2 * periodNs) target = lastTarget + periodNs;
    return target;
}

// First present time of a batch: continue the display timeline while its next
// slot is still ahead, otherwise start now. Never schedules a catch-up burst.
inline int64_t batchStart(int64_t lastPresentNs, int64_t stepNs, int64_t nowNs) {
    if (lastPresentNs <= 0 || stepNs <= 0) return nowNs;
    const int64_t next = lastPresentNs + stepNs;
    return next < nowNs || next > nowNs + stepNs ? nowNs : next;
}

// Phase t (0 = previous real frame, 1 = current one) of the in-between frame
// |phase| of |phases|, from when it is shown. shownNs is its display time
// (the vsync target when aligned), prevShownNs and curShownNs those of the
// previous and current real frames, prevStampNs and curStampNs the queue
// timestamps of the pair (the content's own time).
//  * The share of the display interval already past is the floor: vsync
//    alignment moves frames off the even grid, and t follows them.
//  * When the pair spans more content time than display time (game frames
//    skipped between the two, or a late frame), the content is shown at a
//    constant delay behind the display: the frames run at the content's own
//    speed and the jump falls before the first one, rather than every
//    in-between frame moving faster (research H3 in RESEARCH-camera-turn.md).
// Without usable times (no previous real frame, a batch with no spread, a
// pause longer than maxIntervalNs) the phases are spread evenly.
inline float phaseAt(int phase, int phases, int64_t shownNs, int64_t prevShownNs, int64_t curShownNs,
                     int64_t prevStampNs, int64_t curStampNs, int64_t maxIntervalNs) {
    const float even = phases > 0 ? float(phase) / float(phases) : 0.f;
    if (prevShownNs <= 0 || shownNs <= prevShownNs || shownNs >= curShownNs || curShownNs - prevShownNs > maxIntervalNs)
        return even;
    double t = double(shownNs - prevShownNs) / double(curShownNs - prevShownNs);
    const int64_t interval = curStampNs - prevStampNs;
    if (prevStampNs > 0 && interval > 0 && interval <= maxIntervalNs)
        t = std::max(t, 1.0 - double(curShownNs - shownNs) / double(interval));
    return float(std::clamp(t, 0.0, 1.0));
}

// Smoothed real-frame period from consecutive queue timestamps. Gaps longer
// than maxNs (pauses, loading) are ignored.
inline double updatePeriod(double periodNs, int64_t previousNs, int64_t currentNs, int64_t maxNs) {
    if (previousNs <= 0 || currentNs <= previousNs || currentNs - previousNs > maxNs) return periodNs;
    const double delta = double(currentNs - previousNs);
    return periodNs > 0.0 ? periodNs + 0.25 * (delta - periodNs) : delta;
}

}  // namespace fgv2
