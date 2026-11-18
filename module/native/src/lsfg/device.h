#pragma once
#include <vulkan/vulkan.h>
#include <cstddef>
#include <memory>
#include <vector>

namespace rtx::lsfg {
struct DeviceSetup {
    VkDeviceCreateInfo info{};
    VkPhysicalDeviceFeatures core{};
    VkPhysicalDeviceVulkanMemoryModelFeatures model{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_MEMORY_MODEL_FEATURES};
    VkPhysicalDeviceShaderFloat16Int8Features fp16{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_FLOAT16_INT8_FEATURES};
    VkPhysicalDevice16BitStorageFeatures storage{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_16BIT_STORAGE_FEATURES};
    VkPhysicalDeviceRobustness2FeaturesEXT robust{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ROBUSTNESS_2_FEATURES_EXT};
    std::vector<const char *> extensions;
    std::vector<std::unique_ptr<std::max_align_t[]>> copies;
    bool nullDescriptor = false;
};
void initializeDeviceQueries();
bool prepareDevice(VkPhysicalDevice physical, const VkDeviceCreateInfo *original, DeviceSetup &out);
}
