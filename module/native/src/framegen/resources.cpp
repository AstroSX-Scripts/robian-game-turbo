#include "state.h"
#include "surface.h"
#include "framegen_shaders.h"
#include "log.h"
#include "config.h"
#include "settings.h"
#include "lsfg/runtime.h"
#include "null_fg/vulkan.h"
#include "overlay/vulkan.h"
#include "motion_blur/vulkan.h"
#include <algorithm>

namespace rtx::fg {
bool Api::load(VkDevice device, PFN_vkGetDeviceProcAddr resolver, bool swapchain) {
    if (!resolver) return false;
#define FG_LOAD(name) name = reinterpret_cast<PFN_vk##name>(resolver(device, "vk" #name)); if (!name) return false;
    FG_FUNCTIONS(FG_LOAD)
    FG_LSFG_FUNCTIONS(FG_LOAD)
#undef FG_LOAD
#define FG_LOAD_OPTIONAL(name) name = reinterpret_cast<PFN_vk##name>(resolver(device, "vk" #name));
    FG_QUERY_FUNCTIONS(FG_LOAD_OPTIONAL)
#undef FG_LOAD_OPTIONAL
    CmdCopyBufferToImage = reinterpret_cast<PFN_vkCmdCopyBufferToImage>(resolver(device, "vkCmdCopyBufferToImage"));
    GetSwapchainImagesKHR = reinterpret_cast<PFN_vkGetSwapchainImagesKHR>(resolver(device, "vkGetSwapchainImagesKHR"));
    return !swapchain || GetSwapchainImagesKHR;
}
namespace {
bool image(State &s, Image &out, const char *purpose, VkExtent2D size, VkFormat format, VkImageUsageFlags usage, uint32_t levels = 1) {
    auto &d = *s.device;
    auto &a = d.api;
    VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ci.imageType = VK_IMAGE_TYPE_2D; ci.format = format;
    ci.extent = {size.width, size.height, 1}; ci.mipLevels = levels; ci.arrayLayers = 1; out.mipLevels = levels;
    ci.samples = VK_SAMPLE_COUNT_1_BIT; ci.tiling = VK_IMAGE_TILING_OPTIMAL;
    ci.usage = usage; ci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    VkResult result = a.CreateImage(d.handle, &ci, nullptr, &out.handle);
    if (result != VK_SUCCESS) {
        RTX_WARN("[FrameGen] image creation failed: role=%s format=%d extent=%ux%u usage=0x%x result=%d",
            purpose, int(format), size.width, size.height, usage, int(result));
        return false;
    }
    VkMemoryRequirements req{};
    a.GetImageMemoryRequirements(d.handle, out.handle, &req);
    uint64_t budget = settings().lsfg.engine == lsfg::Lossless ? uint64_t(settings().lsfg.memoryMiB) << 20 : config::framegenImageMemoryBudget;
    if (s.imageMemoryBytes > budget || req.size > budget - s.imageMemoryBytes) {
        RTX_WARN("[FrameGen] image memory budget exceeded: role=%s requested=%llu allocated=%llu budget=%llu",
            purpose, static_cast<unsigned long long>(req.size), static_cast<unsigned long long>(s.imageMemoryBytes),
            static_cast<unsigned long long>(budget));
        return false;
    }
    uint32_t type = UINT32_MAX;
    for (uint32_t i = 0; i < d.memory.memoryTypeCount; ++i)
        if ((req.memoryTypeBits & (1u << i)) && (d.memory.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)) { type = i; break; }
    if (type == UINT32_MAX) {
        RTX_WARN("[FrameGen] no device-local memory type: role=%s compatible=0x%x", purpose, req.memoryTypeBits);
        return false;
    }
    VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    allocation.allocationSize = req.size; allocation.memoryTypeIndex = type;
    result = a.AllocateMemory(d.handle, &allocation, nullptr, &out.memory);
    if (result != VK_SUCCESS) {
        RTX_WARN("[FrameGen] image allocation failed: role=%s bytes=%llu type=%u result=%d",
            purpose, static_cast<unsigned long long>(req.size), type, int(result));
        return false;
    }
    s.imageMemoryBytes += req.size;
    result = a.BindImageMemory(d.handle, out.handle, out.memory, 0);
    if (result != VK_SUCCESS) {
        RTX_WARN("[FrameGen] image bind failed: role=%s result=%d", purpose, int(result));
        return false;
    }
    VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    view.image = out.handle; view.viewType = VK_IMAGE_VIEW_TYPE_2D; view.format = format;
    view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, levels, 0, 1};
    result = a.CreateImageView(d.handle, &view, nullptr, &out.view);
    if (result != VK_SUCCESS) RTX_WARN("[FrameGen] image view failed: role=%s result=%d", purpose, int(result));
    return result == VK_SUCCESS;
}
bool pipeline(State &s, const uint32_t *words, size_t bytes, VkPipeline &out) {
    auto &a = s.device->api;
    VkDevice device = s.device->handle;
    VkShaderModuleCreateInfo ci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    ci.codeSize = bytes; ci.pCode = words;
    VkShaderModule shader = VK_NULL_HANDLE;
    if (a.CreateShaderModule(device, &ci, nullptr, &shader) != VK_SUCCESS) return false;
    VkComputePipelineCreateInfo pi{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    pi.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
    pi.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT; pi.stage.module = shader; pi.stage.pName = "main";
    pi.layout = s.pipelineLayout;
    VkResult result = a.CreateComputePipelines(device, VK_NULL_HANDLE, 1, &pi, nullptr, &out);
    a.DestroyShaderModule(device, shader, nullptr);
    return result == VK_SUCCESS;
}
}
bool allocateImage(State &s, Image &out, const char *purpose, VkExtent2D size, VkFormat format, VkImageUsageFlags usage, uint32_t levels) {
    return image(s, out, purpose, size, format, usage, levels);
}
bool initialize(State &s) {
    auto &a = s.device->api;
    VkDevice device = s.device->handle;
    uint32_t count = 0;
    if (a.GetSwapchainImagesKHR(device, s.handle, &count, nullptr) != VK_SUCCESS || count < s.minImages + 1 || count > 16) return false;
    s.images.resize(count);
    if (a.GetSwapchainImagesKHR(device, s.handle, &count, s.images.data()) != VK_SUCCESS) return false;
    s.images.resize(count); s.acquired.resize(count); s.ready.resize(count); s.readyEpoch.resize(count);
    for (auto &frame : s.frames) {
        auto usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        bool mipmaps = settings().nullFg && !nullFgFrameBlending();
        if (mipmaps) usage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        if (!image(s, frame, "history", s.workExtent, s.format, usage, mipmaps ? 3 : 1)) return false;
    }
    if (framegenEngine() == lsfg::Null) {
        if (!image(s, s.generated, "null_fg_output", s.extent, VK_FORMAT_R8G8B8A8_UNORM,
            VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT) || !nullfg::initialize(s)) return false;
    } else if (settings().lsfg.engine == lsfg::Lossless) {
        VkFormat output = settings().lsfg.hdr ? VK_FORMAT_R16G16B16A16_SFLOAT : VK_FORMAT_R8G8B8A8_UNORM;
        if (!image(s, s.generated, "lsfg_output", s.workExtent, output, VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT)) return false;
        if (!lsfg::initializeRuntime(s)) return false;
    } else {
    VkExtent2D grid{(s.workExtent.width + 15) / 16, (s.workExtent.height + 15) / 16};
    if (!image(s, s.motion, "motion", grid, VK_FORMAT_R32G32B32A32_SFLOAT, VK_IMAGE_USAGE_STORAGE_BIT) ||
        !image(s, s.generated, "output", s.workExtent, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT)) return false;
    VkSamplerCreateInfo sampling{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sampling.magFilter = sampling.minFilter = s.linearSampling ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
    sampling.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    sampling.addressModeU = sampling.addressModeV = sampling.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    if (a.CreateSampler(device, &sampling, nullptr, &s.sampler) != VK_SUCCESS) return false;
    VkDescriptorSetLayoutBinding bindings[4]{};
    for (uint32_t i = 0; i < 4; ++i) {
        bindings[i].binding = i; bindings[i].descriptorCount = 1; bindings[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
        bindings[i].descriptorType = i < 2 ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    }
    VkDescriptorSetLayoutCreateInfo layout{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    layout.bindingCount = 4; layout.pBindings = bindings;
    if (a.CreateDescriptorSetLayout(device, &layout, nullptr, &s.descriptorLayout) != VK_SUCCESS) return false;
    VkPushConstantRange range{VK_SHADER_STAGE_COMPUTE_BIT, 0, 16};
    VkPipelineLayoutCreateInfo pl{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pl.setLayoutCount = 1; pl.pSetLayouts = &s.descriptorLayout; pl.pushConstantRangeCount = 1; pl.pPushConstantRanges = &range;
    if (a.CreatePipelineLayout(device, &pl, nullptr, &s.pipelineLayout) != VK_SUCCESS ||
        !pipeline(s, motionShader, sizeof(motionShader), s.pipelines[0]) ||
        !pipeline(s, interpolateShader, sizeof(interpolateShader), s.pipelines[1])) return false;
    VkDescriptorPoolSize sizes[] = {{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2}, {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 2}};
    VkDescriptorPoolCreateInfo pool{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pool.maxSets = 1; pool.poolSizeCount = 2; pool.pPoolSizes = sizes;
    if (a.CreateDescriptorPool(device, &pool, nullptr, &s.descriptorPool) != VK_SUCCESS) return false;
    VkDescriptorSetAllocateInfo ds{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    ds.descriptorPool = s.descriptorPool; ds.descriptorSetCount = 1; ds.pSetLayouts = &s.descriptorLayout;
    if (a.AllocateDescriptorSets(device, &ds, &s.descriptorSet) != VK_SUCCESS) return false;
    }
    VkCommandPoolCreateInfo cp{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    cp.queueFamilyIndex = s.device->family;
    if (a.CreateCommandPool(device, &cp, nullptr, &s.commandPool) != VK_SUCCESS) return false;
    VkCommandBufferAllocateInfo cb{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    cb.commandPool = s.commandPool; cb.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY; cb.commandBufferCount = 1;
    if (a.AllocateCommandBuffers(device, &cb, &s.command) != VK_SUCCESS) return false;
    VkSemaphoreCreateInfo semaphore{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    for (uint32_t i = 0; i + 1 < s.multiplier; ++i)
        if (a.CreateSemaphore(device, &semaphore, nullptr, &s.acquisitions[i].semaphore) != VK_SUCCESS) return false;
    for (auto &ready : s.ready)
        if (a.CreateSemaphore(device, &semaphore, nullptr, &ready) != VK_SUCCESS) return false;
    VkFenceCreateInfo fence{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    fence.flags = VK_FENCE_CREATE_SIGNALED_BIT;
    if (a.CreateFence(device, &fence, nullptr, &s.fence) != VK_SUCCESS) return false;
    fence.flags = 0;
    for (uint32_t i = 0; i + 1 < s.multiplier; ++i)
        if (a.CreateFence(device, &fence, nullptr, &s.acquisitions[i].fence) != VK_SUCCESS) return false;
    s.initialized = true;
    initializeQueries(s);
    RTX_INFO("[FrameGen] Vulkan x%u ready: native=%ux%u work=%ux%u images=%u mode=%s(%d), private image memory=%llu bytes; native resolution unchanged; output uses backend working extent",
        s.multiplier, s.extent.width, s.extent.height, s.workExtent.width, s.workExtent.height, count, presentModeName(s.presentMode), int(s.presentMode),
        static_cast<unsigned long long>(s.imageMemoryBytes));
    return true;
}
void release(State &s) {
    auto &a = s.device->api;
    VkDevice d = s.device->handle;
    overlay::releaseVulkan(s);
    blur::releaseVulkan(s);
    s.lsfg.reset();
    s.nullfg.reset();
    for (auto &slot : s.acquisitions)
        if (slot.pending) a.WaitForFences(d, 1, &slot.fence, VK_TRUE, UINT64_MAX);
    if (s.commandPool) a.DestroyCommandPool(d, s.commandPool, nullptr);
    if (s.queries) a.DestroyQueryPool(d, s.queries, nullptr);
    for (auto pipeline : s.pipelines) if (pipeline) a.DestroyPipeline(d, pipeline, nullptr);
    if (s.pipelineLayout) a.DestroyPipelineLayout(d, s.pipelineLayout, nullptr);
    if (s.descriptorPool) a.DestroyDescriptorPool(d, s.descriptorPool, nullptr);
    if (s.descriptorLayout) a.DestroyDescriptorSetLayout(d, s.descriptorLayout, nullptr);
    if (s.sampler) a.DestroySampler(d, s.sampler, nullptr);
    auto destroy = [&](Image &image) {
        if (image.view) a.DestroyImageView(d, image.view, nullptr);
        if (image.handle) a.DestroyImage(d, image.handle, nullptr);
        if (image.memory) a.FreeMemory(d, image.memory, nullptr);
    };
    for (auto &frame : s.frames) destroy(frame);
    destroy(s.motion); destroy(s.generated);
    {
        std::lock_guard<std::mutex> lock(s.device->retirementMutex);
        uint64_t epoch = ++s.device->retirementEpoch;
        for (auto semaphore : s.ready) if (semaphore) s.device->retired.push_back({s.surface, epoch, semaphore});
    }
    for (auto &slot : s.acquisitions) {
        if (slot.semaphore) a.DestroySemaphore(d, slot.semaphore, nullptr);
        if (slot.fence) a.DestroyFence(d, slot.fence, nullptr);
    }
    if (s.fence) a.DestroyFence(d, s.fence, nullptr);
    s.frames = {}; s.motion = {}; s.generated = {};
    s.pipelines = {}; s.pipelineLayout = VK_NULL_HANDLE;
    s.descriptorPool = VK_NULL_HANDLE; s.descriptorLayout = VK_NULL_HANDLE;
    s.sampler = VK_NULL_HANDLE; s.commandPool = VK_NULL_HANDLE; s.command = VK_NULL_HANDLE;
    s.queries = VK_NULL_HANDLE; s.fence = VK_NULL_HANDLE;
    s.ready.clear(); s.acquisitions = {}; s.imageMemoryBytes = 0; s.initialized = false;
}
void drainRetired(Device &d, VkSurfaceKHR surface, uint64_t epoch, bool shutdown) {
    std::lock_guard<std::mutex> lock(d.retirementMutex);
    for (auto it = d.retired.begin(); it != d.retired.end();) {
        if (shutdown || (it->surface == surface && it->epoch <= epoch)) {
            d.api.DestroySemaphore(d.handle, it->semaphore, nullptr);
            it = d.retired.erase(it);
        } else ++it;
    }
}
}
