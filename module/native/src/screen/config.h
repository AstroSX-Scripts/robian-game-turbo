#pragma once
#include <cstdint>
#include <string>

namespace rtx::screen {
enum Field : uint32_t { Resolution = 1u, Fps = 2u, Dpi = 4u, Modes = 8u };
inline constexpr unsigned maxModes = 16;
struct Mode { uint32_t width = 0, height = 0; float fps = 0; };
struct Config {
    uint32_t fields = 0, width = 0, height = 0, dpi = 0, modeCount = 0;
    float fps = 0;
    Mode modes[maxModes]{};
};
bool parseProperty(const std::string &key, const std::string &value, Config &out);
}
