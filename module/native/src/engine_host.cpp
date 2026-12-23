#include "engine_host.h"
#include "settings.h"
#include "log.h"
#include "engine/Engine.h"
#include <string>

namespace rtx::host {
bool wantsDisplayInfo() { return profileText().find("VIRTUAL_FRAMEGEN_X2=true") != std::string::npos; }
void reportDisplay(int width, int height, float maxRefreshRate) {
    rgt::engine::setWindowSize(width, height);
    rgt::engine::setDisplayMaxRefreshRate(maxRefreshRate);
}
void startEngine() {
    if (!rgt::engine::loadGraphicsLibraries()) {
        RTX_WARN("[Engine] EGL/GLES unavailable in %s; graphics features off", packageName());
        return;
    }
    const auto &config = settings().screen;
    const std::string &profile = profileText();
    rgt::engine::setFpsPublisher(publishFps);
    rgt::engine::applyLaunchText(profile);
    const bool resolution = (config.fields & screen::Resolution) != 0;
    const float rate = (config.fields & screen::Fps) ? config.fps : 0.f;
    rgt::engine::setScreen(resolution ? int(config.width) : 0, resolution ? int(config.height) : 0, rate);
    rgt::engine::applyConfigText(profile);
    rgt::engine::installHooks();
    watchLiveProfile([](const std::string &text) { rgt::engine::applyConfigText(text); });
    RTX_INFO("[Engine] target=%s resolution=%dx%d screenHz=%.2f profileBytes=%zu", RGT_TARGET_NAME,
        resolution ? int(config.width) : 0, resolution ? int(config.height) : 0, rate, profile.size());
}
}
