#pragma once
#include "settings.h"
#include "engine/device/overrides.h"
#include <string>
namespace game_module {
bool validPackage(const std::string& package);
bool readProperties(const std::string& path, std::string& text, int* error = nullptr);
void parseProperties(const std::string& text, Settings& target, robian::device::Config* rules = nullptr);
}  // namespace game_module
