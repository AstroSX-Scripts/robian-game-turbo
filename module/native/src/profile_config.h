#pragma once
#include "settings.h"
#include "overrides/config.h"
#include <string>
namespace rtx {
bool validPackage(const std::string& package);
bool readProperties(const std::string& path, std::string& text, int* error = nullptr);
void parseProperties(const std::string& text, Settings& target, overrides::Config* rules = nullptr);
}  // namespace rtx
