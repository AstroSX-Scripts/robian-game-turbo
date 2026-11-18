#pragma once
#include "vulkan.h"
#include "../framegen/state.h"
namespace rtx::blur {
struct Vulkan {
    struct History { unsigned write = 0; bool initialized = false, valid = false; uint64_t last = 0; } committed, pending;
    std::shared_ptr<fg::Device> device;
    fg::Image frames[2], flow, output;
    VkSampler sampler = VK_NULL_HANDLE;
    VkDescriptorSetLayout descriptors = VK_NULL_HANDLE;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    VkPipeline motion = VK_NULL_HANDLE, resolve = VK_NULL_HANDLE;
    VkDescriptorPool pool = VK_NULL_HANDLE;
    VkDescriptorSet sets[2]{};
    VkExtent2D grid{};
    bool failed = false, announced = false, recorded = false;
    ~Vulkan();
};
bool initializeVulkan(fg::State &state, Vulkan &blur);
}
