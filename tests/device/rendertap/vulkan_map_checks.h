#pragma once
// RenderTap's Vulkan frame map on a made-up driver: no GPU needed.
#include <functional>
#include <string>
#include <vector>

namespace rendertap_test {
struct VulkanCheck {
    const char* name;
    std::function<bool(std::string&)> run;  // fills the reason on failure
};
// Records and submits a small deferred frame unless |listOnly|. Leaves
// RenderTap off and without a line sink.
std::vector<VulkanCheck> vulkanMapChecks(bool listOnly);
}  // namespace rendertap_test
