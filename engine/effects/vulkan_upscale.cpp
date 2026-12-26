// Vulkan upscaler and anti-aliasing (FXAA, SMAA) passes.
#include "vulkan_internal.h"

namespace virtual_blur {
namespace vulkan_effects {
// Whether a swapchain like |info| can be enlarged and upscaled on |d|.
bool upscaleSupported(const std::shared_ptr<Device>& d, const VkSwapchainCreateInfoKHR& info, VkExtent2D to) {
    if (!d || !d->ready || d->protectedQueues || d->createdFamilies != 1 || d->onlyFamily >= d->families.size())
        return false;
    if (!(d->families[d->onlyFamily].queueFlags & VK_QUEUE_COMPUTE_BIT)) return false;
    // Shared presentable images are not in the present layout the pass expects.
    if (info.presentMode == VK_PRESENT_MODE_SHARED_DEMAND_REFRESH_KHR ||
        info.presentMode == VK_PRESENT_MODE_SHARED_CONTINUOUS_REFRESH_KHR)
        return false;
    if (!surfaceCaps || !formatProperties || info.imageArrayLayers != 1 ||
        (info.flags & VK_SWAPCHAIN_CREATE_PROTECTED_BIT_KHR) || transferOf(info.imageFormat) != Transfer::Copy)
        return false;
    const VkExtent2D from = info.imageExtent;
    if (!from.width || !from.height || to.width < from.width || to.height < from.height ||
        (to.width == from.width && to.height == from.height) || uint64_t(to.width) * to.height > kMostPixels)
        return false;
    VkSurfaceCapabilitiesKHR caps{};
    const auto transfers = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    if (surfaceCaps(d->physical, info.surface, &caps) != VK_SUCCESS ||
        (caps.supportedUsageFlags & transfers) != transfers || caps.maxImageExtent.width < to.width ||
        caps.maxImageExtent.height < to.height)
        return false;
    VkFormatProperties swapchain{}, work{};
    formatProperties(d->physical, info.imageFormat, &swapchain);
    formatProperties(d->physical, VK_FORMAT_R8G8B8A8_UNORM, &work);
    const auto blits = VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_BLIT_DST_BIT |
                       VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
    const auto shader = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT |
                        VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT;
    return (swapchain.optimalTilingFeatures & blits) == blits && (work.optimalTilingFeatures & shader) == shader;
}
// Everything that does not need the swapchain: done before it is created, so
// a failure leaves the game's own swapchain untouched.
bool prepareUpscale(UpscaleChain& u) {
    const Device& device = *u.device;
    if (!allocateDeviceImage(
            device, u.source, u.input, u.format,
            VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
            VK_FORMAT_R8G8B8A8_UNORM, orderedFormat(u.format)) ||
        !allocateWorkImage(device, u.result, u.extent, VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT) ||
        !createSampler(device, VK_FILTER_LINEAR, u.sampler) ||
        !descriptorLayout(device, 2, 0b10, 24, 1, u.descriptors, u.layout, u.pool) ||
        !computePipeline(device, u.layout, sgsrUpscaleShader, sizeof(sgsrUpscaleShader), u.pipelines[0]) ||
        !computePipeline(device, u.layout, sgsrQualityUpscaleShader, sizeof(sgsrQualityUpscaleShader),
                         u.pipelines[1]) ||
        !allocateSets(device, u.pool, u.descriptors, 1, &u.set))
        return false;
    const VkImageView images[] = {u.source.view, u.result.view};
    const VkSampler samplers[] = {u.sampler, VK_NULL_HANDLE};
    writeSet(device, u.set, 2, 0b10, images, samplers);
    return true;
}
static bool prepareAntiAliasCommon(const Device& device, AntiAliasUnit& u) {
    return (u.output.handle || allocateWorkImage(device, u.output, u.extent,
                                                 VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT)) &&
           (u.linear || createSampler(device, VK_FILTER_LINEAR, u.linear)) &&
           (u.point || createSampler(device, VK_FILTER_NEAREST, u.point));
}
static bool prepareFxaaUnit(const Device& device, AntiAliasUnit& u) {
    if (!prepareAntiAliasCommon(device, u) ||
        !descriptorLayout(device, 2, 0b10, 24, 1, u.fxaaDescriptors, u.fxaaLayout, u.fxaaPool) ||
        !computePipeline(device, u.fxaaLayout, fxaaShader, sizeof(fxaaShader), u.fxaaPipeline) ||
        !allocateSets(device, u.fxaaPool, u.fxaaDescriptors, 1, &u.fxaaSet))
        return false;
    const VkImageView images[] = {u.input, u.output.view};
    const VkSampler samplers[] = {u.linear, VK_NULL_HANDLE};
    writeSet(device, u.fxaaSet, 2, 0b10, images, samplers);
    return true;
}
static bool prepareSmaaUnit(const Device& device, AntiAliasUnit& u) {
    auto& a = device.api;
    auto d = device.handle;
    const auto sampledStorage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT;
    const auto lookup = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    if (!prepareAntiAliasCommon(device, u) || !allocateWorkImage(device, u.edges, u.extent, sampledStorage) ||
        !allocateWorkImage(device, u.blend, u.extent, sampledStorage) ||
        !allocateDeviceImage(device, u.area, {uint32_t(smaaAreaWidth), uint32_t(smaaAreaHeight)}, VK_FORMAT_R8G8_UNORM,
                             lookup, VK_FORMAT_R8G8_UNORM) ||
        !allocateDeviceImage(device, u.search, {uint32_t(smaaSearchWidth), uint32_t(smaaSearchHeight)},
                             VK_FORMAT_R8_UNORM, lookup, VK_FORMAT_R8_UNORM))
        return false;
    // Both lookup textures in one host-visible staging buffer.
    const VkDeviceSize areaBytes = VkDeviceSize(smaaAreaWidth) * smaaAreaHeight * 2,
                       searchBytes = VkDeviceSize(smaaSearchWidth) * smaaSearchHeight;
    VkBufferCreateInfo buffer{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    buffer.size = areaBytes + searchBytes;
    buffer.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    buffer.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (a.CreateBuffer(d, &buffer, nullptr, &u.staging) != VK_SUCCESS) {
        u.staging = VK_NULL_HANDLE;
        return false;
    }
    VkMemoryRequirements req{};
    a.GetBufferMemoryRequirements(d, u.staging, &req);
    const auto hostFlags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    uint32_t memory = UINT32_MAX;
    for (uint32_t i = 0; i < device.memory.memoryTypeCount; ++i)
        if ((req.memoryTypeBits & (1u << i)) && (device.memory.memoryTypes[i].propertyFlags & hostFlags) == hostFlags) {
            memory = i;
            break;
        }
    if (memory == UINT32_MAX) return false;
    VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    allocation.allocationSize = req.size;
    allocation.memoryTypeIndex = memory;
    if (a.AllocateMemory(d, &allocation, nullptr, &u.stagingMemory) != VK_SUCCESS) {
        u.stagingMemory = VK_NULL_HANDLE;
        return false;
    }
    void* mapped = nullptr;
    if (a.BindBufferMemory(d, u.staging, u.stagingMemory, 0) != VK_SUCCESS ||
        a.MapMemory(d, u.stagingMemory, 0, VK_WHOLE_SIZE, 0, &mapped) != VK_SUCCESS)
        return false;
    std::memcpy(mapped, smaaAreaTexture, size_t(areaBytes));
    std::memcpy(static_cast<unsigned char*>(mapped) + areaBytes, smaaSearchTexture, size_t(searchBytes));
    a.UnmapMemory(d, u.stagingMemory);
    if (!descriptorLayout(device, 6, 0b100000, 32, 3, u.smaaDescriptors, u.smaaLayout, u.smaaPool) ||
        !computePipeline(device, u.smaaLayout, smaaEdgesShader, sizeof(smaaEdgesShader), u.smaaPipelines[0]) ||
        !computePipeline(device, u.smaaLayout, smaaWeightsShader, sizeof(smaaWeightsShader), u.smaaPipelines[1]) ||
        !computePipeline(device, u.smaaLayout, smaaBlendShader, sizeof(smaaBlendShader), u.smaaPipelines[2]) ||
        !allocateSets(device, u.smaaPool, u.smaaDescriptors, 3, u.smaaSets))
        return false;
    // Bindings: colorTex, edgesTex, blendTex, areaTex, searchTex (point), and
    // the pass's output: edges, weights, then the result.
    const VkImageView outputs[3] = {u.edges.view, u.blend.view, u.output.view};
    const VkSampler samplers[6] = {u.linear, u.linear, u.linear, u.linear, u.point, VK_NULL_HANDLE};
    for (int i = 0; i < 3; ++i) {
        const VkImageView images[6] = {
            i ? u.input : u.edgeInput, u.edges.view, u.blend.view, u.area.view, u.search.view, outputs[i]};
        writeSet(device, u.smaaSets[i], 6, 0b100000, images, samplers);
    }
    return true;
}
// Makes |mode|'s resources on first use; false when it cannot run.
static bool prepareAntiAlias(const Device& device, AntiAliasUnit& u, int mode) {
    bool& ready = mode == AntiAliasSmaa ? u.smaaReady : u.fxaaReady;
    bool& failed = mode == AntiAliasSmaa ? u.smaaFailed : u.fxaaFailed;
    if (ready) return true;
    if (failed) return false;
    ready = mode == AntiAliasSmaa ? prepareSmaaUnit(device, u) : prepareFxaaUnit(device, u);
    if (!ready) {
        failed = true;
        __android_log_print(ANDROID_LOG_WARN, "VirtualAntiAlias", "Vulkan %s setup failed %ux%u", antiAliasName(mode),
                            u.extent.width, u.extent.height);
    }
    return ready;
}
// Records |mode| from u.input, which shaders must be able to read, into
// u.output, left readable by transfers.
static void recordAntiAlias(const Api& a, VkCommandBuffer cmd, AntiAliasUnit& u, int mode) {
    const uint32_t width = u.extent.width, height = u.extent.height;
    if (!u.outputInitialized) {
        initializeLayouts(a, cmd, {u.output.handle});
        u.outputInitialized = true;
    }
    barrier(a, cmd, u.output.handle, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, VK_ACCESS_SHADER_WRITE_BIT);
    if (mode == AntiAliasSmaa) {
        if (!u.smaaInitialized) {
            initializeLayouts(a, cmd, {u.edges.handle, u.blend.handle});
            VkBufferImageCopy copies[2]{};
            copies[0].imageSubresource = copies[1].imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            copies[0].imageExtent = {uint32_t(smaaAreaWidth), uint32_t(smaaAreaHeight), 1};
            copies[1].bufferOffset = VkDeviceSize(smaaAreaWidth) * smaaAreaHeight * 2;
            copies[1].imageExtent = {uint32_t(smaaSearchWidth), uint32_t(smaaSearchHeight), 1};
            const VkImage lookups[2] = {u.area.handle, u.search.handle};
            for (int i = 0; i < 2; ++i) {
                barrier(a, cmd, lookups[i], VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                        VK_ACCESS_TRANSFER_WRITE_BIT);
                a.CmdCopyBufferToImage(cmd, u.staging, lookups[i], VK_IMAGE_LAYOUT_GENERAL, 1, &copies[i]);
                barrier(a, cmd, lookups[i], VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                        VK_ACCESS_SHADER_READ_BIT);
            }
            u.smaaInitialized = true;
        }
        float constants[8] = {1.f / float(width), 1.f / float(height), float(width), float(height)};
        smaaParameters(settings(), constants + 4);
        const VkImage written[3] = {u.edges.handle, u.blend.handle, u.output.handle};
        for (int i = 0; i < 3; ++i) {
            if (i < 2)
                barrier(a, cmd, written[i], VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                        VK_ACCESS_SHADER_WRITE_BIT);
            a.CmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, u.smaaPipelines[i]);
            a.CmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, u.smaaLayout, 0, 1, &u.smaaSets[i], 0,
                                    nullptr);
            a.CmdPushConstants(cmd, u.smaaLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(constants), constants);
            a.CmdDispatch(cmd, (width + 7) / 8, (height + 7) / 8, 1);
            if (i < 2)
                barrier(a, cmd, written[i], VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                        VK_ACCESS_SHADER_READ_BIT);
        }
    } else {
        a.CmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, u.fxaaPipeline);
        a.CmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, u.fxaaLayout, 0, 1, &u.fxaaSet, 0, nullptr);
        dispatchFxaa(a, cmd, u.fxaaLayout, width, height);
    }
    barrier(a, cmd, u.output.handle, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, VK_ACCESS_TRANSFER_READ_BIT);
}
static void recordUpscale(UpscaleChain& u, VkCommandBuffer cmd, VkImage image, int mode, int antiAlias) {
    auto& a = u.device->api;
    if (!u.initialized) initializeLayouts(a, cmd, {u.source.handle, u.result.handle});
    barrier(a, cmd, image, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            VK_ACCESS_TRANSFER_READ_BIT);
    barrier(a, cmd, u.source.handle, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, VK_ACCESS_TRANSFER_WRITE_BIT);
    VkImageCopy corner{};
    corner.srcSubresource = corner.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    corner.extent = {u.input.width, u.input.height, 1};
    a.CmdCopyImage(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, u.source.handle, VK_IMAGE_LAYOUT_GENERAL, 1,
                   &corner);
    barrier(a, cmd, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            VK_ACCESS_TRANSFER_WRITE_BIT);
    if (antiAlias != AntiAliasOff) {
        // Anti-aliasing of the small image, written back over it bit for bit
        // (the RGBA8 view keeps the swapchain's channel order and encoding).
        barrier(a, cmd, u.source.handle, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, VK_ACCESS_SHADER_READ_BIT);
        recordAntiAlias(a, cmd, u.antiAlias, antiAlias);
        barrier(a, cmd, u.source.handle, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                VK_ACCESS_TRANSFER_WRITE_BIT);
        a.CmdCopyImage(cmd, u.antiAlias.output.handle, VK_IMAGE_LAYOUT_GENERAL, u.source.handle,
                       VK_IMAGE_LAYOUT_GENERAL, 1, &corner);
    }
    if (mode == UpscaleSgsr || mode == UpscaleSgsrQuality) {
        barrier(a, cmd, u.source.handle, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, VK_ACCESS_SHADER_READ_BIT);
        barrier(a, cmd, u.result.handle, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, VK_ACCESS_SHADER_WRITE_BIT);
        const float constants[] = {1.f / u.input.width,   1.f / u.input.height,  float(u.input.width),
                                   float(u.input.height), float(u.extent.width), float(u.extent.height)};
        a.CmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, u.pipelines[mode == UpscaleSgsrQuality ? 1 : 0]);
        a.CmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, u.layout, 0, 1, &u.set, 0, nullptr);
        a.CmdPushConstants(cmd, u.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(constants), constants);
        a.CmdDispatch(cmd, (u.extent.width + 7) / 8, (u.extent.height + 7) / 8, 1);
        barrier(a, cmd, u.result.handle, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, VK_ACCESS_TRANSFER_READ_BIT);
        VkImageCopy whole{};
        whole.srcSubresource = whole.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        whole.extent = {u.extent.width, u.extent.height, 1};
        a.CmdCopyImage(cmd, u.result.handle, VK_IMAGE_LAYOUT_GENERAL, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
                       &whole);
    } else {
        // Same formats on both sides, so the blit filters in the game's encoding.
        barrier(a, cmd, u.source.handle, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, VK_ACCESS_TRANSFER_READ_BIT);
        VkImageBlit blit{};
        blit.srcSubresource = blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        blit.srcOffsets[1] = {int32_t(u.input.width), int32_t(u.input.height), 1};
        blit.dstOffsets[1] = {int32_t(u.extent.width), int32_t(u.extent.height), 1};
        a.CmdBlitImage(cmd, u.source.handle, VK_IMAGE_LAYOUT_GENERAL, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
                       &blit, mode == UpscaleNearest ? VK_FILTER_NEAREST : VK_FILTER_LINEAR);
    }
    barrier(a, cmd, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, 0);
}
VkResult upscaleFrame(UpscaleChain& u, VkQueue queue, const VkPresentInfoKHR& info, int mode, VkSemaphore& ready) {
    std::lock_guard<std::mutex> lock(u.mutex);
    int antiAlias = antiAliasing();
    if (antiAlias != AntiAliasOff) {
        u.antiAlias.setInput(u.source, u.input);
        if (!prepareAntiAlias(*u.device, u.antiAlias, antiAlias)) antiAlias = AntiAliasOff;
    }
    const VkResult status =
        submitEffect(u, queue, info, ready, "VirtualUpscale",
                     [&](VkCommandBuffer cmd, VkImage image) { recordUpscale(u, cmd, image, mode, antiAlias); });
    if (!ready) return status;
    if (antiAlias != AntiAliasOff && u.antiAlias.announced != antiAlias) {
        u.antiAlias.announced = antiAlias;
        __android_log_print(ANDROID_LOG_INFO, "VirtualAntiAlias", "Vulkan %s active on the upscaler input %ux%u",
                            antiAliasName(antiAlias), u.input.width, u.input.height);
    }
    if (u.announced != mode) {
        u.announced = mode;
        __android_log_print(ANDROID_LOG_INFO, "VirtualUpscale", "Vulkan upscaler mode=%d %ux%u -> %ux%u", mode,
                            u.input.width, u.input.height, u.extent.width, u.extent.height);
    }
    return status;
}
VkResult antiAliasFrame(VkQueue queue, const VkPresentInfoKHR& info, int mode, VkSemaphore& ready) {
    auto f = findEffect(queue, info.pSwapchains[0], &Swapchain::antiAlias);
    if (!f) return VK_SUCCESS;
    std::lock_guard<std::mutex> lock(f->mutex);
    if (!prepareEffect(*f, "VirtualAntiAlias", "anti-aliasing") || !prepareAntiAlias(*f->device, f->unit, mode))
        return VK_SUCCESS;
    const VkResult status =
        submitEffect(*f, queue, info, ready, "VirtualAntiAlias", [&](VkCommandBuffer cmd, VkImage image) {
            auto& a = f->device->api;
            if (!f->initialized) initializeLayouts(a, cmd, {f->source.handle});
            copyOut(*f, cmd, image, f->source.handle);
            recordAntiAlias(a, cmd, f->unit, mode);
            copyIn(*f, cmd, f->unit.output.handle, image);
        });
    if (ready && f->unit.announced != mode) {
        f->unit.announced = mode;
        __android_log_print(ANDROID_LOG_INFO, "VirtualAntiAlias", "Vulkan %s active %ux%u", antiAliasName(mode),
                            f->extent.width, f->extent.height);
    }
    return status;
}
}  // namespace vulkan_effects
}  // namespace virtual_blur
