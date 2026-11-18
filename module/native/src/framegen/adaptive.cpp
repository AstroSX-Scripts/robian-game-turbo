#include "state.h"
#include "config.h"
#include "log.h"
#include "settings.h"
#include "fps_limiter.h"
#include <algorithm>

namespace rtx::fg {
bool adaptiveEnabled() { return frameLimitHz() <= 0 && !settings().nullFg && (settings().lsfg.engine == lsfg::Lossless ? bool(settings().lsfg.adaptive) : config::framegenAdaptive); }
uint64_t historyGapNs() {
    uint64_t pacingGap = frameIntervalNs() * 3 * framegenMultiplier();
    return std::max(config::framegenMaxSourceIntervalNs, pacingGap);
}
namespace {
void probe(State &s, uint64_t now) {
    auto &g = s.adaptive;
    g.phase = AdaptivePhase::Probe; g.since = now; g.lastProbe = 0;
    g.nativeStart = s.nativePresents; g.earlyChecked = false; g.acceleratedIntervals = 0;
    g.probePresent = {}; g.work = {}; s.history = false; s.queryPending = false;
}
void cooldown(State &s, uint64_t now, const char *reason) {
    auto &g = s.adaptive;
    g.phase = AdaptivePhase::Cooldown; g.since = now; s.history = false; s.queryPending = false;
    RTX_INFO("[FrameGenAdaptive] cooldown: reason=%s duration=%.2f s; native presentation only",
        reason, double(config::framegenCooldownNs)/1e9);
}
}
const char *adaptivePhaseName(AdaptivePhase phase) {
    switch (phase) {
        case AdaptivePhase::Probe: return "probe";
        case AdaptivePhase::Active: return "active";
        case AdaptivePhase::Cooldown: return "cooldown";
    }
    return "unknown";
}
bool chooseGeneration(State &s, uint64_t now, uint64_t sourceInterval) {
    if (settings().nullFg || frameLimitHz() > 0) return chooseTargetGeneration(s, now, sourceInterval);
    if (!adaptiveEnabled()) return true;
    auto &g = s.adaptive;
    if (!g.since) {
        probe(s, now);
        RTX_INFO("[FrameGenAdaptive] probe: measuring native presentation before GPU setup; no source FPS admission limit");
    }
    if (g.phase == AdaptivePhase::Cooldown) {
        if (now - g.since < config::framegenCooldownNs) return false;
        probe(s, now);
    }
    if (g.phase == AdaptivePhase::Probe) {
        if (g.lastProbe && now - g.lastProbe > historyGapNs()) probe(s, now);
        g.lastProbe = now;
        uint64_t elapsed = now - g.since;
        uint64_t native = s.nativePresents - g.nativeStart;
        if (elapsed < config::framegenProbeNs || native < config::framegenProbeSamples) return false;
        g.baselineInterval = elapsed / native;
        g.baselinePresent = g.probePresent.count ? g.probePresent.ns / g.probePresent.count : 0;
        double fps = g.baselineInterval ? 1e9 / double(g.baselineInterval) : 0;
        if (!g.baselineInterval) {
            probe(s, now);
            return false;
        }
        g.phase = AdaptivePhase::Active; g.since = g.activeSince = now;
        g.nativeStart = s.nativePresents; g.generatedStart = s.generatedPresents;
        g.work = {}; g.earlyChecked = false; g.acceleratedIntervals = 0; s.history = false;
        RTX_INFO("[FrameGenAdaptive] active trial: baselineNative=%.1f/s nativePresent=%.3f ms duration=%.2f s requiredTotalGain=%.1f%%; no source FPS limit; submissions are not displayed FPS",
            fps, double(g.baselinePresent)/1e6, double(config::framegenTrialNs)/1e9,
            100*(config::framegenMinSubmitGain - 1));
        return true;
    }
    if (sourceInterval > historyGapNs()) {
        probe(s, now);
        return false;
    }
    if (sourceInterval && sourceInterval < g.baselineInterval / 2) {
        if (++g.acceleratedIntervals >= 4) {
            RTX_INFO("[FrameGenAdaptive] source accelerated relative to baseline; recalibrating without a source FPS cap");
            probe(s, now);
            return false;
        }
    } else g.acceleratedIntervals = 0;
    uint64_t elapsed = now - g.since;
    uint64_t native = s.nativePresents - g.nativeStart;
    uint64_t generated = s.generatedPresents - g.generatedStart;
    bool early = elapsed < config::framegenTrialNs;
    if (early && (g.earlyChecked || elapsed < config::framegenEarlyCheckNs || native < config::framegenTrialSamples)) return true;
    if (!elapsed) return true;
    double nativeRate = double(native) * 1e9 / double(elapsed);
    double generatedRate = double(generated) * 1e9 / double(elapsed);
    double totalRate = nativeRate + generatedRate;
    double baselineRate = 1e9 / double(g.baselineInterval);
    double gain = totalRate / baselineRate;
    double required = baselineRate * config::framegenMinSubmitGain;
    if (double limit = frameLimitHz(); limit > 0) required = std::min(required, limit * 0.98);
    RTX_INFO("[FrameGenAdaptive] %s result: baselineNative=%.1f/s trialNative=%.1f/s generatedSubmit=%.1f/s totalSubmit=%.1f/s netSubmitGain=%.1f%% CPUhook=%.3f ms; not displayed FPS",
        early ? "early" : "trial", baselineRate, nativeRate, generatedRate, totalRate, 100*(gain-1), g.work.milliseconds());
    if (!generated || totalRate < required)
        cooldown(s, now, "no_total_submission_gain");
    else if (early) {
        g.earlyChecked = true;
        return true;
    }
    else if (now - g.activeSince >= config::framegenReprobeNs) {
        probe(s, now);
        RTX_INFO("[FrameGenAdaptive] trial complete; refreshing native baseline without generation");
    } else {
        g.since = now;
        g.nativeStart = s.nativePresents; g.generatedStart = s.generatedPresents;
        g.work = {}; g.earlyChecked = false;
        return true;
    }
    return false;
}
void observeNativePresent(State &s, uint64_t duration) {
    if (adaptiveEnabled() && s.adaptive.phase == AdaptivePhase::Probe)
        s.adaptive.probePresent.add(duration);
}
void observeGenerationCost(State &s, uint64_t duration) {
    if (!adaptiveEnabled() || s.adaptive.phase != AdaptivePhase::Active) return;
    s.adaptive.work.add(duration);
}
}
