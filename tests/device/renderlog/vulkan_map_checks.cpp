// Checks RenderLog's Vulkan frame map: a deferred frame like the games' own
// (a depth and colour pass drawn by secondary command buffers from two
// threads, a depth copy, a HUD pass on the swapchain) goes through the
// wrappers to functions that do nothing, recorded out of order on purpose.
#include "vulkan_map_checks.h"
#include "renderlog/renderlog.h"
#include <vulkan/vulkan.h>
#include <cstring>
#include <memory>
#include <mutex>
#include <thread>

namespace renderlog_test {
namespace {
std::mutex gMutex;
std::vector<std::string> gLines;
void collect(const char* line) {
    std::lock_guard<std::mutex> lock(gMutex);
    gLines.emplace_back(line);
}
bool contains(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }

template <class H>
H handle(uintptr_t value) {
    if constexpr (std::is_pointer_v<H>)
        return reinterpret_cast<H>(value);
    else
        return H(value);
}
uintptr_t gNext = 0x1000;
template <class H>
VkResult create(H* out) {
    *out = handle<H>(gNext += 16);
    return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL createImage(VkDevice, const VkImageCreateInfo*, const VkAllocationCallbacks*,
                                           VkImage* out) {
    return create(out);
}
VKAPI_ATTR VkResult VKAPI_CALL createView(VkDevice, const VkImageViewCreateInfo*, const VkAllocationCallbacks*,
                                          VkImageView* out) {
    return create(out);
}
VKAPI_ATTR VkResult VKAPI_CALL createPass(VkDevice, const VkRenderPassCreateInfo*, const VkAllocationCallbacks*,
                                          VkRenderPass* out) {
    return create(out);
}
VKAPI_ATTR VkResult VKAPI_CALL createFramebuffer(VkDevice, const VkFramebufferCreateInfo*, const VkAllocationCallbacks*,
                                                 VkFramebuffer* out) {
    return create(out);
}
VKAPI_ATTR VkResult VKAPI_CALL createPipelines(VkDevice, VkPipelineCache, uint32_t, const VkGraphicsPipelineCreateInfo*,
                                               const VkAllocationCallbacks*, VkPipeline* out) {
    return create(out);
}
VKAPI_ATTR VkResult VKAPI_CALL createSwapchain(VkDevice, const VkSwapchainCreateInfoKHR*, const VkAllocationCallbacks*,
                                               VkSwapchainKHR* out) {
    return create(out);
}
VKAPI_ATTR VkResult VKAPI_CALL swapchainImages(VkDevice, VkSwapchainKHR, uint32_t* count, VkImage* out) {
    *count = 1;
    if (out) *out = handle<VkImage>(0x800);
    return VK_SUCCESS;
}
VKAPI_ATTR VkResult VKAPI_CALL beginCommands(VkCommandBuffer, const VkCommandBufferBeginInfo*) { return VK_SUCCESS; }
int gDriverPasses = 0;
VKAPI_ATTR void VKAPI_CALL beginPass(VkCommandBuffer, const VkRenderPassBeginInfo*, VkSubpassContents) {
    ++gDriverPasses;
}
VKAPI_ATTR void VKAPI_CALL beginPass2(VkCommandBuffer, const VkRenderPassBeginInfo*, const VkSubpassBeginInfo*) {
    ++gDriverPasses;
}
VKAPI_ATTR void VKAPI_CALL bindPipeline(VkCommandBuffer, VkPipelineBindPoint, VkPipeline) {}
VKAPI_ATTR void VKAPI_CALL setViewport(VkCommandBuffer, uint32_t, uint32_t, const VkViewport*) {}
VKAPI_ATTR void VKAPI_CALL drawIndexed(VkCommandBuffer, uint32_t, uint32_t, uint32_t, int32_t, uint32_t) {}
VKAPI_ATTR void VKAPI_CALL execute(VkCommandBuffer, uint32_t, const VkCommandBuffer*) {}
VKAPI_ATTR void VKAPI_CALL copyImage(VkCommandBuffer, VkImage, VkImageLayout, VkImage, VkImageLayout, uint32_t,
                                     const VkImageCopy*) {}
VKAPI_ATTR void VKAPI_CALL barrier(VkCommandBuffer, VkPipelineStageFlags, VkPipelineStageFlags, VkDependencyFlags,
                                   uint32_t, const VkMemoryBarrier*, uint32_t, const VkBufferMemoryBarrier*, uint32_t,
                                   const VkImageMemoryBarrier*) {}
VKAPI_ATTR VkResult VKAPI_CALL submit(VkQueue, uint32_t, const VkSubmitInfo*, VkFence) { return VK_SUCCESS; }

template <class F>
F wrapped(const char* name, F function) {
    return reinterpret_cast<F>(robian::render_log::route(name, reinterpret_cast<void*>(function)));
}

struct Result {
    std::vector<std::string> map;  // the lines between map begin and map end
    std::string begin;
    int driverPasses = 0, maps = 0;
    bool wrapped2Khr = false;
};

Result runFrames() {
    using namespace robian;
    render_log::Options options;
    options.enabled = true;
    options.firstCalls = 0;
    options.captureEverySeconds = 0;
    render_log::setLineSink(collect);
    render_log::configure(options);

    const auto image = wrapped("vkCreateImage", &createImage);
    const auto view = wrapped("vkCreateImageView", &createView);
    const auto pass = wrapped("vkCreateRenderPass", &createPass);
    const auto framebuffer = wrapped("vkCreateFramebuffer", &createFramebuffer);
    const auto pipelines = wrapped("vkCreateGraphicsPipelines", &createPipelines);
    const auto swapchain = wrapped("vkCreateSwapchainKHR", &createSwapchain);
    const auto images = wrapped("vkGetSwapchainImagesKHR", &swapchainImages);
    const auto begin = wrapped("vkBeginCommandBuffer", &beginCommands);
    // As the engine's MSAA hooks reach it: behind a function RenderLog does not own.
    const auto beginRenderPass = reinterpret_cast<PFN_vkCmdBeginRenderPass>(
        render_log::engineOriginal("vkCmdBeginRenderPass", reinterpret_cast<void*>(&beginPass)));
    const auto beginRenderPass2 = wrapped("vkCmdBeginRenderPass2KHR", &beginPass2);
    const auto bind = wrapped("vkCmdBindPipeline", &bindPipeline);
    const auto viewport = wrapped("vkCmdSetViewport", &setViewport);
    const auto draw = wrapped("vkCmdDrawIndexed", &drawIndexed);
    const auto executeCommands = wrapped("vkCmdExecuteCommands", &execute);
    const auto copy = wrapped("vkCmdCopyImage", &copyImage);
    const auto pipelineBarrier = wrapped("vkCmdPipelineBarrier", &barrier);
    const auto queueSubmit = wrapped("vkQueueSubmit", &submit);

    Result result;
    result.wrapped2Khr = beginRenderPass2 != &beginPass2;
    const VkDevice device = handle<VkDevice>(1);
    auto makeImage = [&](VkFormat format, VkImageUsageFlags usage) {
        VkImageCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        info.format = format;
        info.extent = {1600, 720, 1};
        info.samples = VK_SAMPLE_COUNT_1_BIT;
        info.usage = usage;
        VkImage out{};
        image(device, &info, nullptr, &out);
        return out;
    };
    auto makeView = [&](VkImage of) {
        VkImageViewCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        info.image = of;
        VkImageView out{};
        view(device, &info, nullptr, &out);
        return out;
    };
    const VkImage color = makeImage(VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT);
    const VkImage depth = makeImage(VK_FORMAT_D32_SFLOAT_S8_UINT,
                                    VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
    const VkImage depthCopy = makeImage(VK_FORMAT_D32_SFLOAT_S8_UINT, VK_IMAGE_USAGE_TRANSFER_DST_BIT);
    VkSwapchainCreateInfoKHR chainInfo{};
    chainInfo.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
    chainInfo.imageFormat = VK_FORMAT_B8G8R8A8_UNORM;
    chainInfo.imageExtent = {2400, 1080};
    VkSwapchainKHR chain{};
    swapchain(device, &chainInfo, nullptr, &chain);
    uint32_t count = 1;
    VkImage screen{};
    images(device, chain, &count, &screen);

    VkAttachmentDescription attachments[2]{};
    attachments[0].format = VK_FORMAT_R8G8B8A8_UNORM;
    attachments[0].samples = VK_SAMPLE_COUNT_1_BIT;
    attachments[0].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    attachments[1] = attachments[0];
    attachments[1].format = VK_FORMAT_D32_SFLOAT_S8_UINT;
    attachments[1].storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    VkRenderPassCreateInfo passInfo{};
    passInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
    passInfo.attachmentCount = 2;
    passInfo.pAttachments = attachments;
    passInfo.subpassCount = 1;
    VkRenderPass scenePass{}, hudPass{};
    pass(device, &passInfo, nullptr, &scenePass);
    passInfo.attachmentCount = 1;
    pass(device, &passInfo, nullptr, &hudPass);

    const VkImageView sceneViews[] = {makeView(color), makeView(depth)};
    const VkImageView screenView = makeView(screen);
    VkFramebufferCreateInfo targetInfo{};
    targetInfo.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
    targetInfo.attachmentCount = 2;
    targetInfo.pAttachments = sceneViews;
    VkFramebuffer sceneTarget{}, hudTarget{};
    framebuffer(device, &targetInfo, nullptr, &sceneTarget);
    targetInfo.attachmentCount = 1;
    targetInfo.pAttachments = &screenView;
    framebuffer(device, &targetInfo, nullptr, &hudTarget);

    VkPipelineDepthStencilStateCreateInfo depthState{};
    depthState.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    depthState.depthTestEnable = depthState.depthWriteEnable = VK_TRUE;
    depthState.depthCompareOp = VK_COMPARE_OP_GREATER_OR_EQUAL;
    VkGraphicsPipelineCreateInfo pipelineInfo{};
    pipelineInfo.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    pipelineInfo.pDepthStencilState = &depthState;
    VkPipeline scenePipeline{}, hudPipeline{};
    pipelines(device, VkPipelineCache{}, 1, &pipelineInfo, nullptr, &scenePipeline);
    pipelineInfo.pDepthStencilState = nullptr;
    pipelines(device, VkPipelineCache{}, 1, &pipelineInfo, nullptr, &hudPipeline);

    const VkCommandBuffer first = handle<VkCommandBuffer>(0x100), second = handle<VkCommandBuffer>(0x200);
    const VkCommandBuffer workers[] = {handle<VkCommandBuffer>(0x300), handle<VkCommandBuffer>(0x400)};
    const VkCommandBufferBeginInfo beginInfo{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, nullptr, 0, nullptr};
    const VkViewport area{0, 0, 1280, 720, 0, 1};
    VkClearValue clears[2]{};
    for (int frame = 0; frame < 16; ++frame) {
        if (frame == 2) render_log::requestCapture();
        // The HUD's buffer is recorded before the scene's and submitted after it.
        begin(second, &beginInfo);
        VkRenderPassBeginInfo hud{};
        hud.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
        hud.renderPass = hudPass;
        hud.framebuffer = hudTarget;
        hud.renderArea.extent = {2400, 1080};
        const VkSubpassBeginInfo contents{VK_STRUCTURE_TYPE_SUBPASS_BEGIN_INFO, nullptr, VK_SUBPASS_CONTENTS_INLINE};
        beginRenderPass2(second, &hud, &contents);
        bind(second, VK_PIPELINE_BIND_POINT_GRAPHICS, hudPipeline);
        for (int i = 0; i < 5; ++i) draw(second, 6, 1, 0, 0, 0);

        std::thread threads[2];
        for (int t = 0; t < 2; ++t)
            threads[t] = std::thread([&, t] {
                begin(workers[t], &beginInfo);
                viewport(workers[t], 0, 1, &area);
                bind(workers[t], VK_PIPELINE_BIND_POINT_GRAPHICS, scenePipeline);
                for (int i = 0; i < 100 + t; ++i) draw(workers[t], 300, 1, 0, 0, 0);
            });
        for (auto& thread : threads) thread.join();

        begin(first, &beginInfo);
        VkRenderPassBeginInfo scene{};
        scene.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
        scene.renderPass = scenePass;
        scene.framebuffer = sceneTarget;
        scene.renderArea.extent = {1600, 720};
        scene.clearValueCount = 2;
        scene.pClearValues = clears;
        beginRenderPass(first, &scene, VK_SUBPASS_CONTENTS_SECONDARY_COMMAND_BUFFERS);
        executeCommands(first, 2, workers);
        VkImageMemoryBarrier toCopy{};
        toCopy.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        toCopy.oldLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        toCopy.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        toCopy.image = depth;
        pipelineBarrier(first, 0, 0, 0, 0, nullptr, 0, nullptr, 1, &toCopy);
        copy(first, depth, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, depthCopy, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0,
             nullptr);

        const VkCommandBuffer buffers[] = {first, second};
        VkSubmitInfo submitInfo{};
        submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        submitInfo.commandBufferCount = 2;
        submitInfo.pCommandBuffers = buffers;
        queueSubmit(handle<VkQueue>(2), 1, &submitInfo, VkFence{});
        render_log::frameEnd("vulkan");
    }
    render_log::configure({});
    render_log::setLineSink(nullptr);

    result.driverPasses = gDriverPasses;
    bool inside = false;
    for (const std::string& line : gLines) {
        if (line.compare(0, 13, "=== map begin") == 0) {
            inside = true;
            ++result.maps;
            result.begin = line;
        } else if (line.compare(0, 11, "=== map end") == 0)
            inside = false;
        else if (inside && line.compare(0, 4, "map ") == 0)
            result.map.push_back(line);
    }
    return result;
}
}  // namespace

std::vector<VulkanCheck> vulkanMapChecks(bool listOnly) {
    auto result = std::make_shared<Result>(listOnly ? Result{} : runFrames());
    auto line = [result](size_t i) { return i < result->map.size() ? result->map[i] : std::string("(no line)"); };
    return {
        {"vulkan.map_written_once",
         [=](std::string& why) {
             why = std::to_string(result->maps) + " maps, " + std::to_string(result->map.size()) + " lines; " +
                   result->begin;
             return result->maps == 1 && result->map.size() == 4 && contains(result->begin, "2 render passes") &&
                    contains(result->begin, " 0 recorded before");
         }},
        {"vulkan.scene_pass_with_worker_draws",
         [=](std::string& why) {
             why = line(0);
             return contains(why, "pass draws 201 verts 60300 depth test 201 write 201 compare 0x40") &&
                    contains(why, "viewport 1280x720") && contains(why, "secondaries 2") &&
                    contains(why, "area 1600x720");
         }},
        {"vulkan.depth_attachment",
         [=](std::string& why) {
             why = line(0);
             return contains(why, "1600x720 format 130 DEPTH sampled clear(0)/dont_care stencil load/store");
         }},
        {"vulkan.depth_leaves_the_pass",
         [=](std::string& why) {
             why = line(1) + " / " + line(2);
             return contains(line(1), "DEPTH sampled: attachment -> transfer_src") && contains(line(2), "copy i") &&
                    contains(line(2), " -> i");
         }},
        {"vulkan.hud_pass_last_on_screen",
         [=](std::string& why) {
             why = line(3);
             return contains(why, "pass draws 5 verts 30 area 2400x1080") &&
                    contains(why, "2400x1080 format 44 SCREEN");
         }},
        {"vulkan.calls_reach_the_driver",
         [=](std::string& why) {
             why = std::to_string(result->driverPasses) + " passes begun" +
                   (result->wrapped2Khr ? "" : "; the KHR name is not wrapped");
             return result->driverPasses == 32 && result->wrapped2Khr;
         }},
    };
}
}  // namespace renderlog_test
