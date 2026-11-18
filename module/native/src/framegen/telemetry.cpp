#include "state.h"
#include "config.h"
#include "log.h"
#include "settings.h"

namespace rtx::fg {
void reportPresents(State &s, bool force) {
    if (!settings().nullFg && settings().lsfg.engine == lsfg::Lossless && !settings().lsfg.stats) { s.performance = {}; return; }
    uint64_t now = nowNs();
    if (!s.reportTime) {
        s.reportTime = now;
        s.reportNative = s.nativePresents;
        s.reportGenerated = s.generatedPresents;
        force = true;
    }
    uint64_t elapsed = now - s.reportTime;
    if (elapsed && elapsed >= config::framegenReportIntervalNs) {
        double seconds = double(elapsed) / 1e9;
        uint64_t native = s.nativePresents - s.reportNative;
        uint64_t generated = s.generatedPresents - s.reportGenerated;
        if (settings().nullFg) {
            RTX_INFO("[NullFG.Vulkan] native=%llu generated=%llu nativeSubmit=%.1f/s generatedSubmit=%.1f/s outputSubmit=%.1f/s skipped=%llu gpuBusy=%llu noImage=%llu; maxMultiplier=x2, not displayed FPS",
            static_cast<unsigned long long>(s.nativePresents), static_cast<unsigned long long>(s.generatedPresents),
            native / seconds, generated / seconds, (native + generated) / seconds,
            static_cast<unsigned long long>(s.skipped), static_cast<unsigned long long>(s.gpuBusySkips), static_cast<unsigned long long>(s.noImageSkips));
            const auto &p = s.performance;
            if (s.queries) RTX_INFO("[NullFG.Vulkan] GPU avg ms capture=%.3f motion=%.3f midpoint=%.3f output=%.3f; CPU avg ms record=%.3f submit=%.3f present=%.3f",
                p.capture.milliseconds(), p.motion.milliseconds(), p.interpolation.milliseconds(), p.output.milliseconds(),
                p.record.milliseconds(), p.submit.milliseconds(), p.present.milliseconds());
            else RTX_INFO("[NullFG.Vulkan] GPU timing unavailable; CPU avg ms record=%.3f submit=%.3f present=%.3f",
                p.record.milliseconds(), p.submit.milliseconds(), p.present.milliseconds());
            s.performance = {}; s.reportTime = now; s.reportNative = s.nativePresents; s.reportGenerated = s.generatedPresents;
            return;
        }
        RTX_INFO("[FrameGen] submitted native=%llu generated=%llu skipped=%llu; nativeSubmit=%.1f/s generatedSubmit=%.1f/s outputSubmit=%.1f/s; gpuBusy=%llu noImage=%llu acquireBusy=%llu cadence=%llu historyResets=%llu target=x%u lastBatch=x%u (not displayed FPS)",
            static_cast<unsigned long long>(s.nativePresents), static_cast<unsigned long long>(s.generatedPresents),
            static_cast<unsigned long long>(s.skipped), native / seconds, generated / seconds, (native + generated) / seconds,
            static_cast<unsigned long long>(s.gpuBusySkips), static_cast<unsigned long long>(s.noImageSkips),
            static_cast<unsigned long long>(s.acquireSkips), static_cast<unsigned long long>(s.cadenceSkips),
            static_cast<unsigned long long>(s.historyResets), s.multiplier, s.lastBatch + 1);
        const auto &p = s.performance;
        if (adaptiveEnabled())
            RTX_INFO("[FrameGenAdaptive] window: phase=%s baselineNative=%.1f/s initialized=%d; native-only phases perform no generator capture or acquisition",
                adaptivePhaseName(s.adaptive.phase), s.adaptive.baselineInterval ? 1e9 / double(s.adaptive.baselineInterval) : 0,
                int(s.initialized));
        if (s.queries) {
            RTX_INFO("[FrameGenPerf] GPU avg ms capture=%.3f motion=%.3f interpolateBatch=%.3f outputBatch=%.3f samples=%llu/%llu; native=%ux%u work=%ux%u",
                p.capture.milliseconds(), p.motion.milliseconds(), p.interpolation.milliseconds(), p.output.milliseconds(),
                static_cast<unsigned long long>(p.capture.count), static_cast<unsigned long long>(p.motion.count),
                s.extent.width, s.extent.height, s.workExtent.width, s.workExtent.height);
        } else {
            RTX_INFO("[FrameGenPerf] GPU timing unavailable; native=%ux%u work=%ux%u",
                s.extent.width, s.extent.height, s.workExtent.width, s.workExtent.height);
        }
        RTX_INFO("[FrameGenPerf] CPU wall avg ms fenceWait=%.3f acquire=%.3f record=%.3f submit=%.3f presentCall=%.3f; samples=%llu/%llu/%llu/%llu/%llu",
            p.fence.milliseconds(), p.acquire.milliseconds(), p.record.milliseconds(), p.submit.milliseconds(), p.present.milliseconds(),
            static_cast<unsigned long long>(p.fence.count), static_cast<unsigned long long>(p.acquire.count),
            static_cast<unsigned long long>(p.record.count), static_cast<unsigned long long>(p.submit.count),
            static_cast<unsigned long long>(p.present.count));
        s.performance = {};
        s.reportTime = now;
        s.reportNative = s.nativePresents;
        s.reportGenerated = s.generatedPresents;
    } else if (force) {
        RTX_INFO("[FrameGen] submitted native=%llu generated=%llu skipped=%llu (not displayed FPS)",
            static_cast<unsigned long long>(s.nativePresents), static_cast<unsigned long long>(s.generatedPresents),
            static_cast<unsigned long long>(s.skipped));
    }
}
}
