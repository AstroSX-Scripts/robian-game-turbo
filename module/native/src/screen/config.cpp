#include "config.h"
#include "../log.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <sstream>

namespace rtx::screen {
namespace {
bool number(const std::string &text, uint32_t maximum, uint32_t &out) {
    if (text.empty()) return false;
    uint32_t value = 0;
    for (unsigned char c : text) {
        if (c < '0' || c > '9') return false;
        value = value * 10 + (c - '0');
        if (value > maximum) return false;
    }
    if (!value) return false;
    out = value; return true;
}
bool dimensions(const std::string &text, uint32_t &width, uint32_t &height) {
    auto x = text.find_first_of("xX");
    return x != std::string::npos && number(text.substr(0, x), 16384, width) && number(text.substr(x + 1), 16384, height);
}
bool rate(const std::string &text, float &out) {
    if (text.empty()) return false;
    unsigned dots = 0, digits = 0;
    for (unsigned char c : text) {
        if (c == '.') { if (++dots > 1) return false; }
        else if (c >= '0' && c <= '9') ++digits;
        else return false;
    }
    std::istringstream stream(text);
    float value = 0;
    if (!digits || !(stream >> value) || !std::isfinite(value) || value < 1 || value > 1000) return false;
    out = value; return true;
}
bool modes(const std::string &text, Config &out) {
    std::istringstream stream(text);
    std::string entry;
    Config parsed;
    while (std::getline(stream, entry, ',')) {
        if (parsed.modeCount == maxModes) return false;
        std::istringstream parts(entry);
        std::string size, fps, extra;
        auto &mode = parsed.modes[parsed.modeCount];
        if (!(parts >> size >> fps) || (parts >> extra) || !dimensions(size, mode.width, mode.height) || !rate(fps, mode.fps)) return false;
        for (unsigned i = 0; i < parsed.modeCount; ++i)
            if (parsed.modes[i].width == mode.width && parsed.modes[i].height == mode.height && parsed.modes[i].fps == mode.fps) return false;
        ++parsed.modeCount;
    }
    if (!parsed.modeCount || text.back() == ',') return false;
    out.modeCount = parsed.modeCount;
    std::copy(std::begin(parsed.modes), std::end(parsed.modes), std::begin(out.modes));
    return true;
}
}
bool parseProperty(const std::string &key, const std::string &value, Config &out) {
    uint32_t field = key == "SCREEN_RESOLUTION" ? Resolution : key == "SCREEN_FPS" ? Fps :
        key == "SCREEN_DPI" ? Dpi : key == "SCREEN_MODES" ? Modes : 0u;
    if (!field) return false;
    auto normalized = value;
    std::transform(normalized.begin(), normalized.end(), normalized.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    if (normalized == "default") {
        out.fields &= ~field;
        if (field == Fps) out.fps = 0;
        return true;
    }
    if (field == Fps && normalized == "max") {
        out.fields &= ~Fps;
        out.fps = -1; // Explicitly disable the app's FPS cap, including FPS_LIMIT.
        return true;
    }
    Config parsed = out;
    bool valid = field == Resolution ? dimensions(value, parsed.width, parsed.height) : field == Fps ? rate(value, parsed.fps) :
        field == Dpi ? number(value, 2000, parsed.dpi) : modes(value, parsed);
    if (valid) { parsed.fields |= field; out = parsed; }
    else RTX_WARN("[ScreenConfig] invalid %s; keeping previous value or device default", key.c_str());
    return true;
}
}
