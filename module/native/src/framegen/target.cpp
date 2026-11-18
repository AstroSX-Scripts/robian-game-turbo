#include "target.h"
#include "state.h"
#include "config.h"
#include "settings.h"
#include "fps_limiter.h"
#include "log.h"
#include <algorithm>
#include <cmath>

namespace rtx::fg {
namespace {
void window(State &s, TargetPhase phase, uint64_t now) {
    auto &t = s.target;
    t.phase = phase; t.since = now;
    t.nativeStart = s.nativePresents; t.generatedStart = s.generatedPresents;
    t.accountedGenerated = s.generatedPresents; t.earlyChecked = false;
}
void suspend(State &s, uint64_t now, const char *reason, double native, double total) {
    auto &t = s.target;
    RTX_INFO("[FrameGenTarget] native-only cooldown reason=%s target=%.1f baselineNative=%.1f measuredNative=%.1f totalSubmit=%.1f; original frames have priority",
        reason, frameLimitHz(), t.baseline, native, total);
    if (native + 1 < t.baseline * (settings().nullFg ? .95 : .8)) {
        t.rejectedBaseline = t.baseline; t.rejectedNative = native; t.rejectionLogged = false;
    }
    window(s, TargetPhase::Cooldown, now);
    t.credit = 0; t.requested = 0; t.deficitWindows = 0; t.candidateNative = 0; s.history = false;
}
}
uint32_t generatedFrameBudget(const State &s) {
    return settings().nullFg || frameLimitHz() > 0 ? s.target.requested : s.multiplier - 1;
}
void targetResourcesPrepared(State &s, uint64_t now) {
    if (frameLimitHz() <= 0) return;
    auto &t = s.target;
    if (t.phase != TargetPhase::Trial && t.phase != TargetPhase::Active) return;
    window(s, TargetPhase::Trial, now); t.activeSince = t.last = now;
    RTX_INFO("[FrameGenTarget] resources prepared; trial timing restarted after one-time initialization; baselineNative=%.1f credit=%.3f", t.baseline, t.credit);
}
bool chooseTargetGeneration(State &s, uint64_t now, uint64_t sourceInterval) {
    auto &t = s.target;
    double target = frameLimitHz();
    t.requested = 0;
    if (s.display.generationRejected) { s.history=false; return false; }
    if (target <= 0) {
        if (!t.missingLogged) {
            t.missingLogged = true;
            RTX_WARN("[FrameGenTarget] bypass reason=missing_target; set FPS_LIMIT or SCREEN_FPS above zero; SCREEN_MODES alone is not a target; native frames retained");
        }
        s.history = false;
        return false;
    }
    double reached = target - (settings().nullFg ? std::max(.5, target * .01) : std::max(2.0, target * .03));
    reached = std::max(target * .9, reached);
    if (!t.since) {
        window(s, TargetPhase::Measure, now);
        t.warmupUntil = now + 2000000000ull;
        t.credit = 0; t.baseline = t.candidateNative = 0; t.deficitWindows = 0; s.history = false;
        RTX_INFO("[FrameGenTarget] measuring native-only rate target=%.1f maxMultiplier=x%u startupWarmup=2.0s; effects remain separately configured; no generated pacing waits", target, s.multiplier);
    } else if (t.last && sourceInterval > 2000000000ull) {
        window(s, TargetPhase::Measure, now);
        t.warmupUntil = 0; t.credit = 0; t.baseline = t.candidateNative = 0;
        t.deficitWindows = 0; s.history = false;
        RTX_INFO("[FrameGenTarget] source resumed after %.1f ms; measuring without repeating startup warmup", double(sourceInterval) / 1e6);
    }
    t.last = now;
    if (t.warmupUntil) {
        if (now < t.warmupUntil) return false;
        t.warmupUntil = 0;
        window(s, TargetPhase::Measure, now);
        return false;
    }
    uint64_t successful = s.generatedPresents - t.accountedGenerated;
    t.accountedGenerated = s.generatedPresents;
    t.credit = std::max(0.0, t.credit - double(successful));
    if (t.phase == TargetPhase::Cooldown) {
        uint64_t cooldown = settings().nullFg ? 500000000ull : config::framegenCooldownNs;
        if (now - t.since < cooldown || (settings().nullFg && s.nativePresents - t.nativeStart < 4)) return false;
        if (settings().nullFg) {
            double fresh = double(s.nativePresents - t.nativeStart) * 1e9 / double(now - t.since);
            bool recovered = t.rejectedBaseline > 0 && fresh > t.rejectedNative + std::max(2.0, t.rejectedBaseline * .1);
            if (recovered) t.budgetScale = std::max(1.0 / 16, t.budgetScale * .5);
            RTX_INFO("[FrameGenTarget] native-only recheck: native=%.1f rejectedBaseline=%.1f duringTrial=%.1f recoveredWithoutGeneration=%d budgetScale=%.4f; recovery suggests generation overhead, persistent slowdown requires a fresh source baseline",
                fresh, t.rejectedBaseline, t.rejectedNative, int(recovered), t.budgetScale);
            t.rejectedBaseline = t.rejectedNative = 0;
            t.candidateNative = fresh; t.deficitWindows = fresh < reached ? 1 : 0;
        }
        window(s, TargetPhase::Measure, now);
        RTX_INFO("[FrameGenTarget] remeasuring native-only rate after cooldown target=%.1f", target);
        return false;
    }
    uint64_t elapsed = now - t.since;
    uint64_t native = s.nativePresents - t.nativeStart;
    uint64_t generated = s.generatedPresents - t.generatedStart;
    double seconds = double(elapsed) / 1e9;
    double nativeRate = seconds > 0 ? double(native) / seconds : 0;
    double totalRate = seconds > 0 ? double(native + generated) / seconds : 0;
    if (t.phase == TargetPhase::Measure || t.phase == TargetPhase::Reached) {
        uint64_t probe = settings().nullFg ? 250000000ull : config::framegenProbeNs;
        if (elapsed < probe || native < 4) return false;
        if (nativeRate >= reached) {
            t.deficitWindows = 0; t.candidateNative = 0;
            bool announce = t.phase != TargetPhase::Reached;
            window(s, TargetPhase::Reached, now);
            if (announce) RTX_INFO("[FrameGenTarget] target already reached: native=%.1f target=%.1f; generation and capture bypassed", nativeRate, target);
            return false;
        }
        if (nativeRate <= 0) return false;
        if (!settings().nullFg && t.rejectedBaseline > 0 && std::abs(nativeRate - t.rejectedBaseline) <= std::max(2.0, t.rejectedBaseline * .1)) {
            if (!t.rejectionLogged) {
                t.rejectionLogged = true;
                RTX_INFO("[FrameGenTarget] native-only hold reason=previous_severe_regression native=%.1f rejectedBaseline=%.1f target=%.1f; retry after source rate changes or surface restart", nativeRate, t.rejectedBaseline, target);
            }
            window(s, TargetPhase::Measure, now); t.deficitWindows = 0; t.candidateNative = 0;
            return false;
        }
        t.candidateNative = settings().nullFg ? nativeRate : std::max(t.candidateNative, nativeRate);
        if (++t.deficitWindows < 2) {
            window(s, TargetPhase::Measure, now);
            RTX_INFO("[FrameGenTarget] observing deficit native=%.1f target=%.1f; waiting for another native-only window", nativeRate, target);
            return false;
        }
        t.baseline = t.candidateNative; t.deficitWindows = 0; t.candidateNative = 0;
        t.rejectedBaseline = 0; t.rejectionLogged = false;
        window(s, TargetPhase::Trial, now); t.activeSince = now; t.credit = 0;
        s.history = false;
        RTX_INFO("[FrameGenTarget] fill trial: nativeBaseline=%.1f target=%.1f missing=%.1f/s maxMultiplier=x%u budgetScale=%.4f; native-only baseline, native cadence is not divided",
            t.baseline, target, target - t.baseline, s.multiplier, t.budgetScale);
    } else {
        if (!t.earlyChecked && elapsed >= config::framegenEarlyCheckNs && native >= 4) {
            t.earlyChecked = true;
            if (nativeRate + 1 < t.baseline * .8) {
                suspend(s, now, "native_rate_regressed", nativeRate, totalRate); return false;
            }
        }
        if (elapsed >= config::framegenProbeNs && native >= 4) {
            if (nativeRate >= reached) {
                RTX_INFO("[FrameGenTarget] native recovered to %.1f/s target=%.1f; generation suspended", nativeRate, target);
                window(s, TargetPhase::Reached, now); t.credit = 0; t.deficitWindows = 0; t.candidateNative = 0; s.history = false; return false;
            }
            if (nativeRate + 1 < t.baseline * .95) {
                suspend(s, now, "native_rate_regressed", nativeRate, totalRate); return false;
            }
            double missing = std::max(.1, std::min(target - t.baseline, t.baseline * double(s.multiplier - 1)) * t.budgetScale);
            uint64_t evaluation = std::max(config::framegenProbeNs, uint64_t(std::min(settings().nullFg ? 10e9 : 2e9, 2e9 / missing)));
            if (elapsed >= evaluation) {
                if (!generated || totalRate + 1 < t.baseline * (settings().nullFg ? 1.0 : 1.01)) {
                    suspend(s, now, "no_output_gain", nativeRate, totalRate); return false;
                }
                if (totalRate > target * 1.05 + 2) {
                    window(s, TargetPhase::Measure, now); t.credit = 0; s.history = false;
                    RTX_INFO("[FrameGenTarget] source accelerated; refreshing native-only baseline target=%.1f", target); return false;
                }
                if (now - t.activeSince >= config::framegenReprobeNs) {
                    window(s, TargetPhase::Measure, now); t.credit = 0; s.history = false;
                    RTX_INFO("[FrameGenTarget] refreshing native-only baseline target=%.1f", target); return false;
                }
                RTX_INFO("[FrameGenTarget] filling: target=%.1f baselineNative=%.1f nativeSubmit=%.1f generatedSubmit=%.1f totalSubmit=%.1f; not displayed FPS",
                    target, t.baseline, nativeRate, double(generated) / seconds, totalRate);
                window(s, TargetPhase::Active, now);
            }
        }
    }
    double needed = std::clamp(target / t.baseline - 1.0, 0.0, double(s.multiplier - 1)) * t.budgetScale;
    t.credit = std::min(double(s.multiplier), t.credit + needed);
    t.requested = std::min(s.multiplier - 1, uint32_t(std::floor(t.credit + 1e-6)));
    return t.requested || t.credit + needed >= 1.0 - 1e-6;
}
}
