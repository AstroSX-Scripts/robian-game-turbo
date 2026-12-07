#include "engine_host.h"
#include "settings.h"
#include "log.h"
#include "engine/Engine.h"
#include <cmath>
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
template<size_t N>
std::vector<std::pair<std::string, std::string>> profileValues(const std::string &profile, const char *const (&keys)[N]) {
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
std::vector<std::pair<std::string, std::string>> gpuOptions(const std::string &profile) {
    static constexpr const char *keys[] = {"GPU_NAME", "GPU_VENDOR", "GPU_TYPE", "VENDOR_ID", "DEVICE_ID",
        "OPENGL_ES_VERSION", "VULKAN_VERSION", "GLSL_VERSION", "EGL_VERSION", "DRIVER_VERSION", "DRIVER_NAME", "DRIVER_INFO"};
    return profileValues(profile, keys);
}
std::string trimmed(const std::string &value) {
    const size_t first = value.find_first_not_of(" \t");
    if (first == std::string::npos) return {};
    return value.substr(first, value.find_last_not_of(" \t") - first + 1);
}
// MSAA and texture quality, parsed as the app parses them (core/Msaa.kt,
// core/TextureQuality.kt). Both apply at launch only, as in the virtual app.
void applyLaunchOnlySettings(const std::string &profile) {
    static constexpr const char *keys[] = {"VIRTUAL_MSAA", "VIRTUAL_LOD_BIAS", "VIRTUAL_TEXTURE_FILTERING", "VIRTUAL_ANISOTROPY"};
    int samples = 0, filtering = 0, anisotropy = 0;
    float bias = 0.f;
    for (const auto &[key, raw] : profileValues(profile, keys)) {
        const std::string value = trimmed(raw);
        if (key == "VIRTUAL_MSAA") samples = value == "1x" ? 1 : value == "2x" ? 2 : value == "4x" ? 4 : 0;
        else if (key == "VIRTUAL_TEXTURE_FILTERING") filtering = value == "Balanced" ? 1 : value == "Performance" ? 2 : 0;
        else if (key == "VIRTUAL_ANISOTROPY") {
            char *end = nullptr;
            const long level = std::strtol(value.c_str(), &end, 10);
            if (end && *end == 0 && (level == 1 || level == 2 || level == 4 || level == 8 || level == 16)) anisotropy = int(level);
        } else if (key == "VIRTUAL_LOD_BIAS") {
            char *end = nullptr;
            const float parsed = std::strtof(value.c_str(), &end);
            if (end && end != value.c_str() && *end == 0 && std::isfinite(parsed)) bias = std::fmax(-4.f, std::fmin(4.f, parsed));
        }
    }
    rgt::engine::setTextureSettings(bias, filtering, anisotropy);
    rgt::engine::setMsaa(samples);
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
    applyLaunchOnlySettings(profile);
    rgt::engine::applyConfigText(profile);
    rgt::engine::installHooks();
    watchLiveProfile([](const std::string &text) { rgt::engine::applyConfigText(text); });
    RTX_INFO("[Engine] target=%s resolution=%dx%d screenHz=%.2f profileBytes=%zu", RGT_TARGET_NAME,
        resolution ? int(config.width) : 0, resolution ? int(config.height) : 0, rate, profile.size());
}
}
