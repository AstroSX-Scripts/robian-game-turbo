// Stands in for RenderTapVulkan.cpp when the Vulkan headers are missing
// (Termux: pkg install vulkan-headers): no Vulkan entry points.
#include "RenderTap/RenderTapInternal.h"

namespace rgt::render_tap {
const Table& vulkanTable() {
    static const Table table{Api::Vulkan, "vulkan", nullptr, 0, nullptr, nullptr};
    return table;
}
void vulkanFrameEnd(bool) {}
}  // namespace rgt::render_tap
