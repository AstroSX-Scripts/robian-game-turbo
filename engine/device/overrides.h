#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

// A profile's overrides: "prop>name=value" for system properties and
// "settings.system>", "settings.global>", "settings.secure>" for Android
// settings, "ram>total=GiB" and "ram>free=GiB", as the app writes them. Shared
// by every environment.
namespace robian::device {
enum class Kind : uint32_t { Property, System, Global, Secure, Ram };
struct Rule {
    Kind kind;
    std::string name, value;
};
using Config = std::vector<Rule>;
inline constexpr size_t maxRules = 64, maxWireBytes = 64 * 1024;
bool parseLine(std::string_view line, Config& config);
std::string encode(const Config& config);
bool decode(std::string_view data, Config& config);
void setConfig(Config config);
const Config& config();
const Rule* find(Kind kind, const char* name);
size_t count(Kind kind);
}  // namespace robian::device
