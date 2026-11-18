#pragma once
#include <cstring>
#include <cstdint>

namespace rtx::config {
inline constexpr uint64_t framegenMaxPixels = 8388608;
inline constexpr uint64_t framegenImageMemoryBudget = 128ull * 1024 * 1024;
inline constexpr uint64_t framegenMinSourceIntervalNs = 0;
inline constexpr uint64_t framegenMaxSourceIntervalNs = 250000000;
inline constexpr uint64_t framegenGpuWaitNs = 0;
inline constexpr uint64_t framegenAcquireWaitNs = 0;
inline constexpr uint32_t framegenExtraImages = 2;
inline constexpr uint64_t framegenReportIntervalNs = 2000000000;
inline constexpr uint32_t framegenWorkDivisor = 4;
inline constexpr bool framegenAllowMailbox = true;
inline constexpr bool framegenAdaptive = true;
inline constexpr uint64_t framegenProbeNs = 500000000;
inline constexpr uint32_t framegenProbeSamples = 16;
inline constexpr uint64_t framegenTrialNs = 2000000000;
inline constexpr uint64_t framegenEarlyCheckNs = 250000000;
inline constexpr uint32_t framegenTrialSamples = 16;
inline constexpr uint64_t framegenReprobeNs = 10000000000;
inline constexpr uint64_t framegenCooldownNs = 3000000000;
inline constexpr double framegenMinSubmitGain = 1.02;
inline constexpr int width = 100, height = 100;
inline constexpr bool textureLod = true;
inline constexpr float lodBias = 1.75f;
inline constexpr bool bilinearMipmaps = true;
inline constexpr bool disableAnisotropy = true;
inline constexpr bool unlockEglInterval = true;
inline constexpr unsigned fpsLogIntervals = 120;
// Visual changes require app-specific validation; available but opt-in.
inline constexpr bool fragmentMediump = false;
inline constexpr bool vertexDistanceCulling = false;
inline constexpr float vertexCullDistance = 450.0f;
inline constexpr bool geometryLod = false;
inline constexpr int instanceThreshold = 16;
inline constexpr double instanceScale = 0.65, lagInstanceScale = 0.40;
}
