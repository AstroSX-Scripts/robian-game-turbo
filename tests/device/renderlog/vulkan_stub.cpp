// Stands in for vulkan.cpp when the Vulkan headers are missing
// (Termux: pkg install vulkan-headers): no Vulkan entry points.
#include "renderlog/internal.h"
#include "vulkan_map_checks.h"

namespace robian::render_log {
const Table& vulkanTable() {
    static const Table table{Api::Vulkan, "vulkan", nullptr, 0, nullptr, nullptr};
    return table;
}
void vulkanFrameEnd(bool) {}
void vulkanMapRequest() {}
}  // namespace robian::render_log

namespace renderlog_test {
std::vector<VulkanCheck> vulkanMapChecks(bool) { return {}; }
}  // namespace renderlog_test
