#pragma once
#include <vulkan/vulkan.h>
namespace rtx::fg { struct State; }
namespace rtx::lsfg {
bool initializeRuntime(fg::State &state);
bool prepareRuntime(fg::State &state);
bool generateRuntime(fg::State &state, uint32_t pass, uint32_t count);
uint64_t runtimeMemory(const fg::State &state);
}
