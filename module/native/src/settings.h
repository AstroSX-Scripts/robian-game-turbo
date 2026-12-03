#pragma once
#include <cstdint>
#include "screen/config.h"
#include "lsfg/config.h"
#include "fps_limiter.h"
namespace zygisk { struct Api; }
namespace rtx {
enum ProfileField : uint32_t {
    GpuName = 1u << 0, GpuVendor = 1u << 1, GpuType = 1u << 2,
    VendorId = 1u << 3, DeviceId = 1u << 4, GlesVersion = 1u << 5,
    VulkanVersion = 1u << 6, GlslVersion = 1u << 7, EglVersion = 1u << 8,
    DriverVersion = 1u << 9, DriverName = 1u << 10, DriverInfo = 1u << 11,
    NumericDriverVersion = 1u << 12
};
struct Settings {
    uint32_t enabled = 0;
    uint32_t fpsLimit = 0;
    uint32_t multiplier = 2;
    uint32_t cpuFile = 0;
    uint32_t fields = 0;
    uint32_t gpuType = 0, vendorId = 0, deviceId = 0, vulkanVersion = 0;
    uint32_t glesMajor = 0, glesMinor = 0, glslMajor = 0, glslMinor = 0;
    uint32_t eglMajor = 0, eglMinor = 0, driverNumber = 0;
    char gpuName[256]{}, gpuVendor[256]{};
    char driverVersion[256]{}, driverName[256]{}, driverInfo[256]{};
    screen::Config screen;
    lsfg::Config lsfg;
    uint32_t nullFg = 0;
    uint32_t fpsOverlay = 0;
    uint32_t motionBlur = 0;
    float motionBlurStrength = .25f;
    uint32_t motionBlurDebug = 0;
    uint32_t nullFgFrameBlending = 0;
    uint32_t nullFgPresentLog = 0;
    uint32_t nullFgPresentPacing = 0;
    int32_t gameFps = -1; // Missing key; use the legacy native FPS_LIMIT if set.
};
const Settings &settings();
inline bool motionBlurEnabled() { return settings().motionBlur && settings().motionBlurStrength > 0; }
inline lsfg::Engine framegenEngine() { return settings().nullFg ? lsfg::Null : lsfg::Engine(settings().lsfg.engine); }
inline uint32_t framegenMultiplier() { return settings().nullFg ? 2u : settings().multiplier; }
inline bool nullFgFrameBlending() { return settings().nullFg && settings().nullFgFrameBlending; }
inline bool framegenPolicyAllowsGeneration() { return !settings().nullFg || frameLimitHz() > 0; }
inline bool eglFrameGeneration() { return framegenPolicyAllowsGeneration() && (framegenEngine() == lsfg::Lossless || framegenEngine() == lsfg::Null) && framegenMultiplier() > 1; }
inline bool eglPresentationHooks() { return eglFrameGeneration() || settings().fpsOverlay || motionBlurEnabled(); }
bool loadSettings(zygisk::Api *api, const char *package, uint32_t uid);
const char *packageName();
void settingsCompanion(int socket);
}
