#include "engine_host.h"
#include "settings.h"
#include "log.h"
#include "engine/Engine.h"
#include <cstdlib>
#include <string>
#include <utility>
#include <vector>

namespace rtx::host {
namespace {
// The app stores profiles with java.util.Properties, which escapes ':' '=' '#'
// '!' and backslashes. The virtual environment reads them back through the same
// class; undo the escapes so the engine sees the same values.
std::string unescape(const std::string &value) {
    std::string out;
    for (size_t i = 0; i < value.size(); ++i) {
        if (value[i] != '\\' || i + 1 == value.size()) { out += value[i]; continue; }
        char next = value[++i];
        switch (next) {
            case 't': out += '\t'; break;
            case 'n': out += '\n'; break;
            case 'r': out += '\r'; break;
            case 'f': out += '\f'; break;
            case 'u':
                if (i + 4 < value.size()) {
                    unsigned long code = std::strtoul(value.substr(i + 1, 4).c_str(), nullptr, 16);
                    if (code < 0x80) out += char(code);
                    else if (code < 0x800) { out += char(0xC0 | (code >> 6)); out += char(0x80 | (code & 0x3F)); }
                    else { out += char(0xE0 | (code >> 12)); out += char(0x80 | ((code >> 6) & 0x3F)); out += char(0x80 | (code & 0x3F)); }
                    i += 4;
                    break;
                }
                out += next; break;
            default: out += next; break;
        }
    }
    return out;
}
std::vector<std::pair<std::string, std::string>> gpuOptions(const std::string &profile) {
    static constexpr const char *keys[] = {"GPU_NAME", "GPU_VENDOR", "GPU_TYPE", "VENDOR_ID", "DEVICE_ID",
        "OPENGL_ES_VERSION", "VULKAN_VERSION", "GLSL_VERSION", "EGL_VERSION", "DRIVER_VERSION", "DRIVER_NAME", "DRIVER_INFO"};
    std::vector<std::pair<std::string, std::string>> options;
    size_t start = 0;
    while (start < profile.size()) {
        size_t end = profile.find('\n', start);
        if (end == std::string::npos) end = profile.size();
        std::string line = profile.substr(start, end - start);
        start = end + 1;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        size_t equal = line.find('=');
        if (equal == std::string::npos || line[0] == '#') continue;
        const std::string key = line.substr(0, equal);
        for (const char *wanted : keys)
            if (key == wanted) { options.emplace_back(key, unescape(line.substr(equal + 1))); break; }
    }
    return options;
}
}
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
    rgt::engine::setGpuConfig(gpuOptions(profile));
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
