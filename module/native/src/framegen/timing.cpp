#include "state.h"
#include "log.h"
#include "settings.h"
#include <cmath>

namespace rtx::fg {
void initializeQueries(State &s) {
    if (!settings().nullFg && settings().lsfg.engine == lsfg::Lossless && !settings().lsfg.stats) return;
    auto &d = *s.device;
    auto &a = d.api;
    if (!d.timestampBits || d.timestampBits > 64 || !std::isfinite(d.properties.limits.timestampPeriod) ||
        d.properties.limits.timestampPeriod <= 0 || !a.CreateQueryPool || !a.DestroyQueryPool ||
        !a.CmdResetQueryPool || !a.CmdWriteTimestamp || !a.GetQueryPoolResults) {
        RTX_INFO("[FrameGenPerf] GPU timestamps unavailable; CPU timings only");
        return;
    }
    VkQueryPoolCreateInfo info{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
    info.queryType = VK_QUERY_TYPE_TIMESTAMP; info.queryCount = maxTimestampQueries;
    VkResult result = a.CreateQueryPool(d.handle, &info, nullptr, &s.queries);
    if (result != VK_SUCCESS) {
        s.queries = VK_NULL_HANDLE;
        RTX_INFO("[FrameGenPerf] GPU query pool unavailable: %d; CPU timings only", int(result));
    } else {
        RTX_INFO("[FrameGenPerf] GPU timestamps enabled: bits=%u period=%.3f ns", d.timestampBits, d.properties.limits.timestampPeriod);
    }
}
void collectQueries(State &s) {
    if (!s.queryPending || !s.queries || !s.recordedQueries) return;
    s.queryPending = false;
    uint64_t ticks[maxTimestampQueries]{};
    auto &d = *s.device;
    VkResult result = d.api.GetQueryPoolResults(d.handle, s.queries, 0, s.recordedQueries,
        sizeof(ticks), ticks, sizeof(uint64_t), VK_QUERY_RESULT_64_BIT);
    if (result != VK_SUCCESS) return;
    uint64_t mask = d.timestampBits == 64 ? UINT64_MAX : ((uint64_t(1) << d.timestampBits) - 1);
    auto duration = [&](unsigned first, unsigned last) {
        return static_cast<uint64_t>(double((ticks[last] - ticks[first]) & mask) * d.properties.limits.timestampPeriod);
    };
    s.performance.capture.add(duration(0, 1));
    if (s.recordedQueries >= 5) {
        s.performance.motion.add(duration(1, 2));
        uint64_t interpolation = 0, output = 0;
        for (uint32_t i = 0; 4 + 2*i < s.recordedQueries; ++i) {
            interpolation += duration(2 + 2*i, 3 + 2*i);
            output += duration(3 + 2*i, 4 + 2*i);
        }
        s.performance.interpolation.add(interpolation);
        s.performance.output.add(output);
    }
}
}
