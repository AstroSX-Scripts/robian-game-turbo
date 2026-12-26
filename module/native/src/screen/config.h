#pragma once
#include <cstdint>
#include <string>

namespace game_module::screen {
enum Field : uint32_t { Resolution = 1u, Fps = 2u, Dpi = 4u };
struct Config {
    uint32_t fields = 0, width = 0, height = 0, dpi = 0;
    float fps = 0;
};
bool parseProperty(const std::string& key, const std::string& value, Config& out);
}  // namespace game_module::screen
