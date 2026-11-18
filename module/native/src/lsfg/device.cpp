#include "device.h"
#include "shaders.h"
#include "../hooks.h"
#include "../log.h"
#include <algorithm>
#include <cstring>
#include <map>

namespace rtx::lsfg {
namespace {
PFN_vkGetPhysicalDeviceFeatures2 features;
PFN_vkGetPhysicalDeviceProperties properties;
PFN_vkEnumerateDeviceExtensionProperties extensions;
size_t nodeSize(VkStructureType type) {
    switch (type) {
#define NODE(tag, type) case tag: return sizeof(type);
    NODE(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, VkPhysicalDeviceFeatures2)
    NODE(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES, VkPhysicalDeviceVulkan11Features)
    NODE(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES, VkPhysicalDeviceVulkan12Features)
    NODE(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES, VkPhysicalDeviceVulkan13Features)
    NODE(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_MEMORY_MODEL_FEATURES, VkPhysicalDeviceVulkanMemoryModelFeatures)
    NODE(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_FLOAT16_INT8_FEATURES, VkPhysicalDeviceShaderFloat16Int8Features)
    NODE(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_16BIT_STORAGE_FEATURES, VkPhysicalDevice16BitStorageFeatures)
    NODE(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ROBUSTNESS_2_FEATURES_EXT, VkPhysicalDeviceRobustness2FeaturesEXT)
    NODE(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES, VkPhysicalDeviceTimelineSemaphoreFeatures)
    NODE(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_INDEXING_FEATURES, VkPhysicalDeviceDescriptorIndexingFeatures)
    NODE(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROTECTED_MEMORY_FEATURES, VkPhysicalDeviceProtectedMemoryFeatures)
    NODE(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MULTIVIEW_FEATURES, VkPhysicalDeviceMultiviewFeatures)
    NODE(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SAMPLER_YCBCR_CONVERSION_FEATURES, VkPhysicalDeviceSamplerYcbcrConversionFeatures)
    NODE(VK_STRUCTURE_TYPE_DEVICE_PRIVATE_DATA_CREATE_INFO, VkDevicePrivateDataCreateInfo)
#undef NODE
    default: return 0;
    }
}
}
void initializeDeviceQueries() {
    features = reinterpret_cast<PFN_vkGetPhysicalDeviceFeatures2>(findOriginalSymbol("libvulkan.so", "vkGetPhysicalDeviceFeatures2"));
    properties = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties>(findOriginalSymbol("libvulkan.so", "vkGetPhysicalDeviceProperties"));
    extensions = reinterpret_cast<PFN_vkEnumerateDeviceExtensionProperties>(findOriginalSymbol("libvulkan.so", "vkEnumerateDeviceExtensionProperties"));
}
bool prepareDevice(VkPhysicalDevice physical, const VkDeviceCreateInfo *original, DeviceSetup &out) {
    try {
        auto code = shaders();
        if (!code || !original || !features || !properties || !extensions || original->enabledExtensionCount > 512 ||
            (original->enabledExtensionCount && !original->ppEnabledExtensionNames)) return false;
        auto bypass = [](const char *reason) { RTX_WARN("[LSFG] device bypass: %s", reason); return false; };
        VkPhysicalDeviceProperties caps{}; properties(physical, &caps);
        uint32_t api = caps.apiVersion & ~4095u;
        if (api < VK_API_VERSION_1_1 || (code->version > 0x10300 && api < VK_API_VERSION_1_2) ||
            (code->version > 0x10500 && api < VK_API_VERSION_1_3)) return bypass("shader version exceeds real Vulkan API");
        uint32_t count = 0;
        if (extensions(physical, nullptr, &count, nullptr) != VK_SUCCESS || count > 4096) return bypass("extension query failed");
        std::vector<VkExtensionProperties> available(count);
        if (count && extensions(physical, nullptr, &count, available.data()) != VK_SUCCESS) return bypass("extension query incomplete");
        available.resize(count);
        auto has = [&](const char *name) {
            return std::any_of(available.begin(), available.end(), [&](const auto &item) { return !std::strcmp(item.extensionName, name); });
        };
        out.info = *original;
        if (original->enabledExtensionCount) out.extensions.assign(original->ppEnabledExtensionNames,
            original->ppEnabledExtensionNames + original->enabledExtensionCount);
        auto add = [&](const char *name, bool core) {
            for (const char *item : out.extensions) if (item && !std::strcmp(item, name)) return true;
            if (!has(name)) return core;
            out.extensions.push_back(name); return true;
        };
        VkPhysicalDeviceRobustness2FeaturesEXT robust{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ROBUSTNESS_2_FEATURES_EXT};
        VkPhysicalDevice16BitStorageFeatures storage{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_16BIT_STORAGE_FEATURES, &robust};
        VkPhysicalDeviceShaderFloat16Int8Features fp16{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_FLOAT16_INT8_FEATURES, &storage};
        VkPhysicalDeviceVulkanMemoryModelFeatures model{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_MEMORY_MODEL_FEATURES, &fp16};
        VkPhysicalDeviceFeatures2 real{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &model};
        features(physical, &real);
        uint32_t needs = code->requirements;
#define REQUIRE(bit, field) if ((needs & bit) && !real.features.field) return bypass("required " #field " is unavailable");
        REQUIRE(WriteImage, shaderStorageImageWriteWithoutFormat)
        REQUIRE(ReadImage, shaderStorageImageReadWithoutFormat)
        REQUIRE(ExtendedImage, shaderStorageImageExtendedFormats)
        REQUIRE(Gather, shaderImageGatherExtended)
        REQUIRE(Int16, shaderInt16)
        REQUIRE(Int64, shaderInt64)
#undef REQUIRE
        if (code->memoryModel && (!model.vulkanMemoryModel || !add(VK_KHR_VULKAN_MEMORY_MODEL_EXTENSION_NAME, api >= VK_API_VERSION_1_2)))
            return bypass("Vulkan memory model unavailable");
        if ((needs & MemoryDeviceScope) && !model.vulkanMemoryModelDeviceScope) return bypass("memory model device scope unavailable");
        if ((needs & Float16) && (!fp16.shaderFloat16 || !add(VK_KHR_SHADER_FLOAT16_INT8_EXTENSION_NAME, api >= VK_API_VERSION_1_2)))
            return bypass("FP16 unavailable");
        if (((needs & Storage16) && !storage.storageBuffer16BitAccess) || ((needs & Uniform16) && !storage.uniformAndStorageBuffer16BitAccess) ||
            ((needs & Push16) && !storage.storagePushConstant16) || ((needs & Input16) && !storage.storageInputOutput16)) return bypass("16-bit storage unavailable");
        bool nullDescriptor = robust.nullDescriptor && has(VK_EXT_ROBUSTNESS_2_EXTENSION_NAME);
        if (nullDescriptor) add(VK_EXT_ROBUSTNESS_2_EXTENSION_NAME, false);
        std::vector<const VkBaseInStructure *> nodes;
        auto node = static_cast<const VkBaseInStructure *>(original->pNext);
        while (node && nodes.size() < 64) { nodes.push_back(node); node = node->pNext; }
        if (node) return bypass("feature chain too long");
        int last = -1;
        for (size_t i = 0; i < nodes.size(); ++i) {
            auto t = nodes[i]->sType;
            if (t == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2 || t == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES ||
                t == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES || t == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_MEMORY_MODEL_FEATURES ||
                t == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_FLOAT16_INT8_FEATURES || t == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_16BIT_STORAGE_FEATURES ||
                t == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ROBUSTNESS_2_FEATURES_EXT) last = int(i);
        }
        std::map<VkStructureType, void *> copied;
        VkBaseOutStructure *head = nullptr, *tail = nullptr;
        for (int i = 0; i <= last; ++i) {
            size_t size = nodeSize(nodes[i]->sType);
            if (!size) return bypass("unknown feature prefix cannot be copied safely");
            auto memory = std::make_unique<std::max_align_t[]>((size + sizeof(std::max_align_t) - 1) / sizeof(std::max_align_t));
            std::memcpy(memory.get(), nodes[i], size);
            auto copy = reinterpret_cast<VkBaseOutStructure *>(memory.get());
            out.copies.push_back(std::move(memory));
            copied[copy->sType] = copy;
            if (tail) tail->pNext = copy; else head = copy;
            tail = copy;
        }
        if (tail) tail->pNext = reinterpret_cast<VkBaseOutStructure *>(const_cast<VkBaseInStructure *>(nodes[last]->pNext));
        out.info.pNext = head ? head : original->pNext;
        auto find = [&](VkStructureType type) -> void * {
            auto found = copied.find(type);
            return found == copied.end() ? nullptr : found->second;
        };
        auto prepend = [&](auto &value) { value.pNext = const_cast<void *>(out.info.pNext); out.info.pNext = &value; };
        auto *feature2 = static_cast<VkPhysicalDeviceFeatures2 *>(find(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2));
        out.core = feature2 ? feature2->features : original->pEnabledFeatures ? *original->pEnabledFeatures : VkPhysicalDeviceFeatures{};
#define ENABLE(bit, field) if (needs & bit) out.core.field = VK_TRUE;
        ENABLE(WriteImage, shaderStorageImageWriteWithoutFormat) ENABLE(ReadImage, shaderStorageImageReadWithoutFormat)
        ENABLE(ExtendedImage, shaderStorageImageExtendedFormats) ENABLE(Gather, shaderImageGatherExtended)
        ENABLE(Int16, shaderInt16) ENABLE(Int64, shaderInt64)
#undef ENABLE
        if (feature2) feature2->features = out.core;
        else out.info.pEnabledFeatures = &out.core;
        auto *v12 = static_cast<VkPhysicalDeviceVulkan12Features *>(find(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES));
        if (code->memoryModel) {
            if (v12) { v12->vulkanMemoryModel = VK_TRUE; if (needs & MemoryDeviceScope) v12->vulkanMemoryModelDeviceScope = VK_TRUE; }
            else {
                auto *existing = static_cast<VkPhysicalDeviceVulkanMemoryModelFeatures *>(find(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_MEMORY_MODEL_FEATURES));
                auto *target = existing ? existing : &out.model;
                target->vulkanMemoryModel = VK_TRUE;
                if (needs & MemoryDeviceScope) target->vulkanMemoryModelDeviceScope = VK_TRUE;
                if (!existing) prepend(out.model);
            }
        }
        if (needs & Float16) {
            if (v12) v12->shaderFloat16 = VK_TRUE;
            else {
                auto *existing = static_cast<VkPhysicalDeviceShaderFloat16Int8Features *>(find(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_FLOAT16_INT8_FEATURES));
                auto *target = existing ? existing : &out.fp16; target->shaderFloat16 = VK_TRUE;
                if (!existing) prepend(out.fp16);
            }
        }
        if (needs & (Storage16 | Uniform16 | Push16 | Input16)) {
            auto *v11 = static_cast<VkPhysicalDeviceVulkan11Features *>(find(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES));
            auto *existing = static_cast<VkPhysicalDevice16BitStorageFeatures *>(find(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_16BIT_STORAGE_FEATURES));
            if (v11) {
                if (needs & Storage16) v11->storageBuffer16BitAccess = VK_TRUE;
                if (needs & Uniform16) v11->uniformAndStorageBuffer16BitAccess = VK_TRUE;
                if (needs & Push16) v11->storagePushConstant16 = VK_TRUE;
                if (needs & Input16) v11->storageInputOutput16 = VK_TRUE;
            } else {
                auto *target = existing ? existing : &out.storage;
                if (needs & Storage16) target->storageBuffer16BitAccess = VK_TRUE;
                if (needs & Uniform16) target->uniformAndStorageBuffer16BitAccess = VK_TRUE;
                if (needs & Push16) target->storagePushConstant16 = VK_TRUE;
                if (needs & Input16) target->storageInputOutput16 = VK_TRUE;
                if (!existing) prepend(out.storage);
            }
        }
        if (nullDescriptor) {
            auto *existing = static_cast<VkPhysicalDeviceRobustness2FeaturesEXT *>(find(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ROBUSTNESS_2_FEATURES_EXT));
            if (existing) existing->nullDescriptor = VK_TRUE;
            else { out.robust.nullDescriptor = VK_TRUE; prepend(out.robust); }
        }
        out.nullDescriptor = nullDescriptor;
        out.info.enabledExtensionCount = uint32_t(out.extensions.size()); out.info.ppEnabledExtensionNames = out.extensions.data();
        return true;
    } catch (const std::exception &error) { RTX_WARN("[LSFG] device setup bypass: %s", error.what()); return false; }
}
}
