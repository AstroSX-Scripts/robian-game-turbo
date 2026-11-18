#pragma once
#include "config.h"
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace rtx::lsfg {
inline constexpr size_t maxShaderBytes = 32 * 1024 * 1024;
struct Shaders {
    std::vector<std::vector<uint8_t>> code;
    bool fp16 = false, memoryModel = true;
    uint32_t requirements = 0, version = 0;
    std::vector<uint8_t> load(const std::string &name) const;
};
enum Requirement : uint32_t { WriteImage = 1, ReadImage = 2, ExtendedImage = 4, Gather = 8,
    Int16 = 16, Int64 = 32, Float16 = 64, MemoryDeviceScope = 128,
    Storage16 = 256, Uniform16 = 512, Push16 = 1024, Input16 = 2048 };
bool loadShaderBundle(const Config &config, uint32_t user, std::string &bundle);
bool acceptShaderBundle(const std::string &bundle);
std::shared_ptr<const Shaders> shaders();
void clearShaders();
}
