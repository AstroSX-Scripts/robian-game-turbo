#pragma once
#include <cstddef>
#include <cstdint>
#include <string>

namespace rtx::cpu {
inline constexpr size_t maxContentBytes = 256 * 1024;
bool readContent(uint32_t user, std::string &content);
void setContent(std::string content, bool ready = false);
void registerHooks();
}
