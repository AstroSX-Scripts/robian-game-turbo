#include "surface.h"
#include "config.h"
#include "log.h"
#include "settings.h"
#include <algorithm>

namespace rtx::fg {
VkExtent2D workingExtent(VkExtent2D native) {
    if (framegenEngine() != lsfg::Legacy) return native;
    static_assert(config::framegenWorkDivisor >= 1 && config::framegenWorkDivisor <= 16);
    uint32_t d = config::framegenWorkDivisor;
    return {(native.width + d - 1) / d, (native.height + d - 1) / d};
}
const char *presentModeName(VkPresentModeKHR mode) {
    switch (mode) {
        case VK_PRESENT_MODE_MAILBOX_KHR: return "MAILBOX";
        case VK_PRESENT_MODE_IMMEDIATE_KHR: return "IMMEDIATE";
        case VK_PRESENT_MODE_FIFO_KHR: return "FIFO";
        case VK_PRESENT_MODE_FIFO_RELAXED_KHR: return "FIFO_RELAXED";
        default: return "UNKNOWN";
    }
}
namespace {
bool formatSupported(Device &d, const SurfaceQueries &q, const char *purpose, VkFormat format,
                     VkExtent2D size, VkImageUsageFlags usage, VkFormatFeatureFlags features) {
    VkFormatProperties props{};
    q.format(d.physical, format, &props);
    if ((props.optimalTilingFeatures & features) != features) {
        RTX_WARN("[FrameGen] bypass surface: %s_format_features format=%d required=0x%x actual=0x%x",
            purpose, int(format), features, props.optimalTilingFeatures);
        return false;
    }
    VkImageFormatProperties image{};
    VkResult result = q.image(d.physical, format, VK_IMAGE_TYPE_2D, VK_IMAGE_TILING_OPTIMAL, usage, 0, &image);
    if (result != VK_SUCCESS || size.width > image.maxExtent.width || size.height > image.maxExtent.height ||
        !(image.sampleCounts & VK_SAMPLE_COUNT_1_BIT)) {
        RTX_WARN("[FrameGen] bypass surface: %s_image_support format=%d usage=0x%x result=%d requested=%ux%u max=%ux%u samples=0x%x",
            purpose, int(format), usage, int(result), size.width, size.height,
            image.maxExtent.width, image.maxExtent.height, image.sampleCounts);
        return false;
    }
    return true;
}
}
bool prepareSwapchain(Device &d, const SurfaceQueries &q, const VkSwapchainCreateInfoKHR &info,
                      VkSwapchainCreateInfoKHR &tuned, uint32_t &minimumImages) {
    uint64_t pixels = uint64_t(info.imageExtent.width) * info.imageExtent.height;
    RTX_INFO("[FrameGen] surface request: extent=%ux%u pixels=%llu format=%d colorSpace=%d usage=0x%x flags=0x%x layers=%u mode=%d images=%u sharing=%d",
        info.imageExtent.width, info.imageExtent.height, static_cast<unsigned long long>(pixels), int(info.imageFormat),
        int(info.imageColorSpace), info.imageUsage, info.flags, info.imageArrayLayers, int(info.presentMode), info.minImageCount, int(info.imageSharingMode));
    auto bypass = [&](const char *reason) {
        RTX_WARN("[FrameGen] bypass surface: reason=%s", reason);
        return false;
    };
    bool lossless = framegenEngine() == lsfg::Lossless;
    bool null = framegenEngine() == lsfg::Null;
    if (lossless && !d.lsfgCapable) return bypass("lsfg_device_requirements");
    if (info.presentMode == VK_PRESENT_MODE_MAILBOX_KHR && !config::framegenAllowMailbox) {
        RTX_INFO("[FrameGen] bypass surface: reason=mailbox_generation_disabled; original swapchain and presentation retained; no frame capture, extra acquire or generated present");
        return false;
    }
    if (info.pNext) {
        auto *node = static_cast<const VkBaseInStructure *>(info.pNext);
        for (unsigned i = 0; node && i < 16; ++i, node = node->pNext)
            RTX_INFO("[FrameGen] surface extension[%u]: sType=%d", i, int(node->sType));
        return bypass("swapchain_extension_chain");
    }
    if (info.flags) return bypass("swapchain_flags");
    if (info.imageArrayLayers != 1) return bypass("array_layers");
    if (!pixels) return bypass("zero_extent");
    if (null && !nullFgFrameBlending() && std::max(info.imageExtent.width, info.imageExtent.height) < 4) return bypass("null_fg_mipmap_extent");
    if (pixels > config::framegenMaxPixels) {
        RTX_WARN("[FrameGen] extent budget: pixels=%llu max=%llu (module budget, not a GPU capability)",
            static_cast<unsigned long long>(pixels), static_cast<unsigned long long>(config::framegenMaxPixels));
        return bypass("extent_budget");
    }
    bool color = info.imageFormat == VK_FORMAT_R8G8B8A8_UNORM || info.imageFormat == VK_FORMAT_R8G8B8A8_SRGB ||
                 info.imageFormat == VK_FORMAT_B8G8R8A8_UNORM || info.imageFormat == VK_FORMAT_B8G8R8A8_SRGB;
    if (lossless && settings().lsfg.hdr) color = info.imageFormat == VK_FORMAT_R16G16B16A16_SFLOAT ||
        info.imageFormat == VK_FORMAT_A2B10G10R10_UNORM_PACK32 || info.imageFormat == VK_FORMAT_A2R10G10B10_UNORM_PACK32;
    if (!color) return bypass("swapchain_color_format");
    if (info.presentMode != VK_PRESENT_MODE_FIFO_KHR && info.presentMode != VK_PRESENT_MODE_MAILBOX_KHR &&
        info.presentMode != VK_PRESENT_MODE_IMMEDIATE_KHR && info.presentMode != VK_PRESENT_MODE_FIFO_RELAXED_KHR)
        return bypass("shared_or_extended_present_mode");
    if (info.imageSharingMode == VK_SHARING_MODE_CONCURRENT) {
        if (!info.pQueueFamilyIndices) return bypass("queue_family_list_missing");
        bool containsFamily = false;
        for (uint32_t i = 0; i < info.queueFamilyIndexCount; ++i)
            if (info.pQueueFamilyIndices[i] == d.family) containsFamily = true;
        if (!containsFamily) return bypass("queue_family_not_shared");
    }
    VkSurfaceCapabilitiesKHR caps{};
    VkResult result = q.capabilities(d.physical, info.surface, &caps);
    if (result != VK_SUCCESS) {
        RTX_WARN("[FrameGen] surface capabilities result=%d", int(result));
        return bypass("capabilities_query_failed");
    }
    RTX_INFO("[FrameGen] surface caps: supportedUsage=0x%x requiredTransfers=0x%x minImages=%u maxImages=%u extent=%ux%u..%ux%u",
        caps.supportedUsageFlags, VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
        caps.minImageCount, caps.maxImageCount, caps.minImageExtent.width, caps.minImageExtent.height,
        caps.maxImageExtent.width, caps.maxImageExtent.height);
    if (!(caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT)) return bypass("missing_transfer_src_usage");
    if (!(caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_DST_BIT)) return bypass("missing_transfer_dst_usage");
    if (caps.maxImageCount && caps.maxImageCount <= caps.minImageCount) return bypass("no_extra_image_capacity");
    auto work = workingExtent(info.imageExtent);
    const auto &limits = d.properties.limits;
    if ((work.width+7)/8 > limits.maxComputeWorkGroupCount[0] ||
        (work.height+7)/8 > limits.maxComputeWorkGroupCount[1]) return bypass("compute_dispatch_limit");
    VkExtent2D grid{(work.width+15)/16, (work.height+15)/16};
    if (lossless) {
        for (VkFormat format : {VK_FORMAT_R8_UNORM, VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_R16G16B16A16_SFLOAT})
            if (!formatSupported(d, q, "lsfg_intermediate", format, work,
                VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT)) return false;
    }
    VkFormatFeatureFlags captureFeatures = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_BLIT_DST_BIT;
    if (lossless || null) captureFeatures |= VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
    if (work.width != info.imageExtent.width || work.height != info.imageExtent.height)
        captureFeatures |= VK_FORMAT_FEATURE_BLIT_SRC_BIT;
    if (null && !nullFgFrameBlending()) captureFeatures |= VK_FORMAT_FEATURE_BLIT_SRC_BIT;
    if (!formatSupported(d, q, "capture", info.imageFormat, work,
            VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | (null && !nullFgFrameBlending() ? VK_IMAGE_USAGE_TRANSFER_SRC_BIT : 0), captureFeatures) ||
        !formatSupported(d, q, "output", lossless && settings().lsfg.hdr ? VK_FORMAT_R16G16B16A16_SFLOAT : VK_FORMAT_R8G8B8A8_UNORM, work,
            VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT | VK_FORMAT_FEATURE_BLIT_SRC_BIT) ||
        (null && !formatSupported(d, q, "null_fg_flow", VK_FORMAT_R8G8B8A8_UNORM, {(work.width+7)/8, (work.height+7)/8},
            VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
            VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT)) ||
        (!lossless && !null && !formatSupported(d, q, "motion", VK_FORMAT_R32G32B32A32_SFLOAT, grid,
            VK_IMAGE_USAGE_STORAGE_BIT, VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT))) return false;
    tuned = info;
    tuned.imageUsage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    tuned.clipped = VK_FALSE;
    uint32_t extraImages = std::max(config::framegenExtraImages, framegenMultiplier() - 1);
    uint64_t requested = uint64_t(std::max(info.minImageCount, caps.minImageCount)) + extraImages;
    requested = std::max(requested, uint64_t(caps.minImageCount) + 1);
    uint64_t limit = caps.maxImageCount ? caps.maxImageCount : UINT32_MAX;
    tuned.minImageCount = static_cast<uint32_t>(std::min(requested, limit));
    minimumImages = caps.minImageCount;
    return true;
}
}
