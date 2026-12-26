#pragma once
#include "target.h"
#include <string>
#include <utility>
#include <vector>

// Control surface of the shared graphics engine (resolution/FPS/upscaler hooks,
// motion blur, frame generation, GPU identity). Each target calls this from
// its own host glue: JNI in the virtual environment, Zygisk in the module.
namespace robian::engine {

// Receives native, generated and displayed frames per second once a second
// (displayed is -1 when unknown). Without one the engine writes the counter
// file beside the profile, which only the virtual target can do.
// frameTenths: average time between the game's frames, in tenths of a millisecond (0 = unknown).
using FpsPublisher = void (*)(int nativeFps, int generatedFps, int displayedFps, int frameTenths);
void setFpsPublisher(FpsPublisher publisher);

void setDisplayMaxRefreshRate(float fps);
// Reduced render size and the game's frame cap; 0 leaves each unchanged.
void setScreen(int width, int height, float fps);
// The real display size, so reduced windows can be shown at that size.
void setWindowSize(int width, int height);
// False for a host that does not scale Android's own drawing (WindowRaster):
// its windows then keep their size, and only the game's are reduced. Call
// before any window is made.
void setAndroidUiReduced(bool reduced);
long long presentedFrames();
// {scaleX, scaleY} from window pixels into the game's drawing size.
void touchScale(float out[2]);
// VIRTUAL_LOW_LATENCY as it is now. A host that can then asks Android for each touch as it comes.
bool lowLatencyWanted();
void setUpscaler(int mode);

// Profile text (key=value lines) as written by the app. The virtual target also
// re-reads a file; the module applies text it received from its companion.
void applyConfigText(const std::string& text);
// The keys of the same text that are read once at launch: GPU identity, MSAA,
// texture quality. Call before the hooks are installed.
void applyLaunchText(const std::string& text);
// A key's value in such a text, or an empty string.
std::string profileValue(const std::string& text, const std::string& key);
#if ENGINE_HAS_LIVE_CONFIG_FILE
void setLiveConfigPath(const std::string& path);
#endif

void setMotionBlur(bool enabled);
void setMotionBlurSettings(float strength, float exposureMs, int scale, int timeoutMs, int memoryMb, bool debug,
                           bool log);

// GPU identity keys (GPU_NAME, GPU_VENDOR, ...). Applies once.
void setGpuConfig(const std::vector<std::pair<std::string, std::string>>& options);

// Installs the EGL/Vulkan/native-window hooks. Safe to call repeatedly.
// Makes EGL/GLES callable. Call before anything else that may draw; returns
// false when the graphics libraries cannot be used (then do not install hooks).
bool loadGraphicsLibraries();

// MSAA limit (VIRTUAL_MSAA): 1, 2 or 4 samples at most; anything else is no limit.
// Read once at launch, before the game creates its surfaces.
void setMsaa(int samples);
// Texture quality (VIRTUAL_LOD_BIAS, VIRTUAL_TEXTURE_FILTERING, VIRTUAL_ANISOTROPY).
// Read once at launch, before the game sets up its textures.
void setTextureSettings(float lodBias, int filtering, int anisotropy);
void installHooks();

// Frame generation without the hooks, for a surface the app renders itself
// (the test screen): frame blending and the generated-frame counter go
// through the same output path as a game's. recordNativeFrame counts one
// frame the app queued.
void startFrameGenerationOutput();
void recordNativeFrame();

}  // namespace robian::engine
