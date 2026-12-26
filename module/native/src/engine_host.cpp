#include "engine_host.h"
#include "settings.h"
#include "log.h"
#include "engine/engine.h"
#include <string>

namespace game_module::host {
bool wantsDisplayInfo() { return profileText().find("VIRTUAL_FRAMEGEN_X2=true") != std::string::npos; }
void reportDisplay(int width, int height, float maxRefreshRate) {
    robian::engine::setWindowSize(width, height);
    robian::engine::setDisplayMaxRefreshRate(maxRefreshRate);
}
void startEngine() {
    if (!robian::engine::loadGraphicsLibraries()) {
        MODULE_WARN("[Engine] EGL/GLES unavailable in %s; graphics features off", packageName());
        return;
    }
    const auto& config = settings().screen;
    const std::string& profile = profileText();
    robian::engine::setFpsPublisher(publishFps);
    robian::engine::applyLaunchText(profile);
    const bool resolution = (config.fields & screen::Resolution) != 0;
    const float rate = (config.fields & screen::Fps) ? config.fps : 0.f;
    robian::engine::setScreen(resolution ? int(config.width) : 0, resolution ? int(config.height) : 0, rate);
    robian::engine::applyConfigText(profile);
    robian::engine::installHooks();
    watchLiveProfile([](const std::string& text) { robian::engine::applyConfigText(text); });
    MODULE_INFO("[Engine] target=%s resolution=%dx%d screenHz=%.2f profileBytes=%zu", ENGINE_TARGET_NAME,
                resolution ? int(config.width) : 0, resolution ? int(config.height) : 0, rate, profile.size());
}
}  // namespace game_module::host
