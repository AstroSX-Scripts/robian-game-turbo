#pragma once
#include <cstddef>
#include <cstdint>
#include <string>

namespace game_module::cpu {
inline constexpr size_t maxContentBytes = 256 * 1024;
// Reads a cpuinfo snapshot from an explicit path (the app's per-package file).
bool readPath(const std::string& path, std::string& content);
void setContent(std::string content, bool ready = false);
void registerHooks();
}  // namespace game_module::cpu
