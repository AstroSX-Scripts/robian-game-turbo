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
    const std::string& profile = profileText();
    robian::engine::setFpsPublisher(publishFps);
    robian::engine::start(profile, {});
    watchLiveProfile([](const std::string& text) { robian::engine::applyConfigText(text); });
    MODULE_INFO("[Engine] target=%s profileBytes=%zu", ENGINE_TARGET_NAME, profile.size());
}
}  // namespace game_module::host
