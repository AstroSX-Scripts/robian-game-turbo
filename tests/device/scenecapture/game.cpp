// The Vulkan "game" of the SceneCapture tests (see game.h).
#include "game.h"
#include "scenecapture/scenecapture.h"
#include "scenecapture/vulkan.h"
#include <dlfcn.h>
#include <algorithm>
#include <cstring>
#include <ctime>

namespace scenecapture_test {

std::vector<Rect> sceneOf(int index, int width, int height) {
    return {
        {0, height / 2, width, height / 2, 0.002f, 0xFF406030u},
        {width / 8 + index * 7 % (width / 4), height / 4, width / 6, height / 2, 0.05f + float(index % 10) * 0.001f,
         0xFF2020D0u},
        {width / 2 - index * 5 % (width / 4), height / 3, width / 10, height / 3, 0.4f, 0xFF20D0D0u},
    };
}
std::vector<Rect> hudOf(int index, int width, int height) {
    return {
        {10, height - 110, 100, 100, 0, 0xFFFFFFFFu},
        {width - 60 - index % 8, 12, 40, 16, 0, 0xFF00FF00u},
    };
}
Rect at(const std::vector<Rect>& rects, int x, int y, float clearDepth, uint32_t clearColor) {
    Rect out{0, 0, 0, 0, clearDepth, clearColor};
    for (const Rect& r : rects)
        if (x >= r.x && y >= r.y && x < r.x + r.width && y < r.y + r.height) out = r;
    return out;
}

#define GAME_INSTANCE_API(X)                                                                                 \
    X(EnumeratePhysicalDevices)                                                                              \
    X(GetPhysicalDeviceMemoryProperties) X(GetPhysicalDeviceProperties) X(GetPhysicalDeviceFormatProperties) \
        X(DestroyInstance) X(CreateDevice) X(GetDeviceProcAddr)
#define GAME_DEVICE_API(X)                                                                                         \
    X(DestroyDevice)                                                                                               \
    X(GetDeviceQueue) X(CreateImage) X(DestroyImage) X(GetImageMemoryRequirements) X(AllocateMemory) X(FreeMemory) \
        X(BindImageMemory) X(CreateImageView) X(DestroyImageView) X(CreateRenderPass) X(DestroyRenderPass)         \
            X(CreateFramebuffer) X(DestroyFramebuffer) X(CreateCommandPool) X(DestroyCommandPool)                  \
                X(AllocateCommandBuffers) X(BeginCommandBuffer) X(EndCommandBuffer) X(CmdBeginRenderPass)          \
                    X(CmdEndRenderPass) X(CmdClearAttachments) X(CmdPipelineBarrier) X(CmdCopyImage)               \
                        X(CmdCopyImageToBuffer) X(QueueSubmit) X(CreateFence) X(DestroyFence) X(WaitForFences)     \
                            X(ResetFences) X(DeviceWaitIdle) X(CreateBuffer) X(DestroyBuffer)                      \
                                X(GetBufferMemoryRequirements) X(BindBufferMemory) X(MapMemory) X(CreateQueryPool) \
                                    X(DestroyQueryPool) X(CmdResetQueryPool) X(CmdWriteTimestamp)                  \
                                        X(GetQueryPoolResults)

struct Game::Impl {
#define GAME_DECLARE(name) PFN_vk##name name = nullptr;
    GAME_INSTANCE_API(GAME_DECLARE)
    GAME_DEVICE_API(GAME_DECLARE)
#undef GAME_DECLARE
    VkInstance instance{};
    VkPhysicalDevice physical{};
    VkDevice device{};
    VkQueue queue{};
    VkPhysicalDeviceMemoryProperties memory{};
    float timestampNs = 1;
    int width = 0, height = 0;
    VkFormat depthFormat{};
    bool stencil = false, tapped = false;
    struct Image {
        VkImage image{};
        VkDeviceMemory memory{};
        VkImageView view{};
    } color, depth, screens[kFrames];
    VkRenderPass scenePass{}, hudPass{};
    VkFramebuffer target{};
    VkCommandPool pool{};
    VkCommandBuffer commands[kFrames * 2]{};  // the second half for Split
    VkFence fences[kFrames]{};
    VkQueryPool queries{};
    VkBuffer readback{};
    VkDeviceMemory readbackMemory{};
    void* mapped = nullptr;
    std::vector<uint32_t> pixels;

    uint32_t memoryType(uint32_t bits, VkMemoryPropertyFlags flags) const {
        for (uint32_t i = 0; i < memory.memoryTypeCount; ++i)
            if ((bits & (1u << i)) && (memory.memoryTypes[i].propertyFlags & flags) == flags) return i;
        return 0;
    }
    bool create(Image& out, VkFormat format, VkImageUsageFlags usage, VkImageAspectFlags aspect) {
        VkImageCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        info.imageType = VK_IMAGE_TYPE_2D;
        info.format = format;
        info.extent = {uint32_t(width), uint32_t(height), 1};
        info.mipLevels = info.arrayLayers = 1;
        info.samples = VK_SAMPLE_COUNT_1_BIT;
        info.usage = usage;
        if (CreateImage(device, &info, nullptr, &out.image) != VK_SUCCESS) return false;
        VkMemoryRequirements needs{};
        GetImageMemoryRequirements(device, out.image, &needs);
        VkMemoryAllocateInfo allocation{};
        allocation.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        allocation.allocationSize = needs.size;
        allocation.memoryTypeIndex = memoryType(needs.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        if (AllocateMemory(device, &allocation, nullptr, &out.memory) != VK_SUCCESS ||
            BindImageMemory(device, out.image, out.memory, 0) != VK_SUCCESS)
            return false;
        VkImageViewCreateInfo view{};
        view.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        view.image = out.image;
        view.viewType = VK_IMAGE_VIEW_TYPE_2D;
        view.format = format;
        view.subresourceRange = {aspect, 0, 1, 0, 1};
        return CreateImageView(device, &view, nullptr, &out.view) == VK_SUCCESS;
    }
    bool createPass(VkFormat depthFormat, bool load, VkRenderPass& out) {
        VkAttachmentDescription attachments[2]{};
        for (int i = 0; i < 2; ++i) {
            const VkImageLayout layout =
                i ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            attachments[i].format = i ? depthFormat : VK_FORMAT_R8G8B8A8_UNORM;
            attachments[i].samples = VK_SAMPLE_COUNT_1_BIT;
            attachments[i].loadOp = attachments[i].stencilLoadOp =
                load ? VK_ATTACHMENT_LOAD_OP_LOAD : VK_ATTACHMENT_LOAD_OP_CLEAR;
            attachments[i].initialLayout = load ? layout : VK_IMAGE_LAYOUT_UNDEFINED;
            attachments[i].finalLayout = layout;
        }
        const VkAttachmentReference colorReference{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        const VkAttachmentReference depthReference{1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
        VkSubpassDescription subpass{};
        subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        subpass.colorAttachmentCount = 1;
        subpass.pColorAttachments = &colorReference;
        subpass.pDepthStencilAttachment = &depthReference;
        VkSubpassDependency dependencies[2]{};
        for (int i = 0; i < 2; ++i) {
            dependencies[i].srcSubpass = i ? 0 : VK_SUBPASS_EXTERNAL;
            dependencies[i].dstSubpass = i ? VK_SUBPASS_EXTERNAL : 0;
            dependencies[i].srcStageMask = dependencies[i].dstStageMask = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
            dependencies[i].srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
            dependencies[i].dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
        }
        VkRenderPassCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
        info.attachmentCount = 2;
        info.pAttachments = attachments;
        info.subpassCount = 1;
        info.pSubpasses = &subpass;
        info.dependencyCount = 2;
        info.pDependencies = dependencies;
        return CreateRenderPass(device, &info, nullptr, &out) == VK_SUCCESS;
    }
    void fill(VkCommandBuffer cmd, const std::vector<Rect>& rects, bool withDepth) {
        for (const Rect& r : rects) {
            VkClearAttachment clears[2]{};
            clears[0].aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            for (int c = 0; c < 4; ++c)
                clears[0].clearValue.color.float32[c] = float((r.rgba >> (8 * c)) & 255u) / 255.f;
            clears[1].aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
            clears[1].clearValue.depthStencil.depth = r.depth;
            const VkClearRect area{{{r.x, r.y}, {uint32_t(r.width), uint32_t(r.height)}}, 0, 1};
            CmdClearAttachments(cmd, withDepth ? 2 : 1, clears, 1, &area);
        }
    }
    void barrier(VkCommandBuffer cmd, VkImage image, VkImageLayout from, VkImageLayout to) {
        VkImageMemoryBarrier b{};
        b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        b.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
        b.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
        b.oldLayout = from;
        b.newLayout = to;
        b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.image = image;
        b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        CmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr,
                           0, nullptr, 1, &b);
    }
    bool createTargets();
    void destroyTargets() {
        for (Image* image : {&color, &depth, &screens[0], &screens[1], &screens[2]}) {
            if (image->view) DestroyImageView(device, image->view, nullptr);
            if (image->image) DestroyImage(device, image->image, nullptr);
            if (image->memory) FreeMemory(device, image->memory, nullptr);
            *image = {};
        }
        if (target) DestroyFramebuffer(device, target, nullptr);
        target = {};
    }
    void stop() {
        if (device) {
            DeviceWaitIdle(device);
            destroyTargets();
            if (scenePass) DestroyRenderPass(device, scenePass, nullptr);
            if (hudPass) DestroyRenderPass(device, hudPass, nullptr);
            for (VkFence fence : fences)
                if (fence) DestroyFence(device, fence, nullptr);
            if (queries) DestroyQueryPool(device, queries, nullptr);
            if (readback) DestroyBuffer(device, readback, nullptr);
            if (readbackMemory) FreeMemory(device, readbackMemory, nullptr);
            if (pool) DestroyCommandPool(device, pool, nullptr);
            if (tapped) robian::scene_capture::destroyDevice(device);
            DestroyDevice(device, nullptr);
        }
        if (instance) DestroyInstance(instance, nullptr);
    }
};

namespace {
std::vector<VkImage> gScreens;
// No window in Termux: the "swapchain" is the game's own images.
VKAPI_ATTR VkResult VKAPI_CALL swapchainImages(VkDevice, VkSwapchainKHR, uint32_t* count, VkImage* images) {
    if (images) std::copy(gScreens.begin(), gScreens.end(), images);
    *count = uint32_t(gScreens.size());
    return VK_SUCCESS;
}
VkResult plainDevice(PFN_vkCreateDevice create, VkPhysicalDevice physical, const VkDeviceCreateInfo* info,
                     const VkAllocationCallbacks* allocator, VkDevice* out) {
    return create(physical, info, allocator, out);
}
uint64_t gSwapchain = 0x5C;
VkSwapchainKHR swapchainHandle() {
    VkSwapchainKHR handle{};
    const uint64_t value = gSwapchain;
    std::memcpy(&handle, &value, sizeof(handle));
    return handle;
}
int64_t nowNs() {
    timespec t{};
    clock_gettime(CLOCK_MONOTONIC, &t);
    return int64_t(t.tv_sec) * 1000000000LL + t.tv_nsec;
}
}  // namespace

bool Game::Impl::createTargets() {
    const VkImageUsageFlags copies = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    const VkImageAspectFlags depthAspect = VK_IMAGE_ASPECT_DEPTH_BIT | (stencil ? VK_IMAGE_ASPECT_STENCIL_BIT : 0);
    if (!create(color, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | copies,
                VK_IMAGE_ASPECT_COLOR_BIT) ||
        !create(depth, depthFormat, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | copies, depthAspect))
        return false;
    gScreens.clear();
    for (auto& screen : screens) {
        if (!create(screen, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | copies,
                    VK_IMAGE_ASPECT_COLOR_BIT))
            return false;
        gScreens.push_back(screen.image);
    }
    if (tapped) {
        const auto images = reinterpret_cast<PFN_vkGetSwapchainImagesKHR>(
            robian::scene_capture::route("vkGetSwapchainImagesKHR", reinterpret_cast<void*>(&swapchainImages)));
        VkImage got[kFrames];
        uint32_t want = kFrames;
        images(device, swapchainHandle(), &want, got);
    }
    const VkImageView views[] = {color.view, depth.view};
    VkFramebufferCreateInfo framebuffer{};
    framebuffer.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
    framebuffer.renderPass = scenePass;
    framebuffer.attachmentCount = 2;
    framebuffer.pAttachments = views;
    framebuffer.width = uint32_t(width);
    framebuffer.height = uint32_t(height);
    framebuffer.layers = 1;
    return CreateFramebuffer(device, &framebuffer, nullptr, &target) == VK_SUCCESS;
}

bool Game::recreate(std::string& error) {
    Impl& g = *impl_;
    g.DeviceWaitIdle(g.device);
    if (g.tapped) robian::scene_capture::destroySwapchain(swapchainHandle());
    ++gSwapchain;
    g.destroyTargets();
    if (g.createTargets()) return true;
    error = "images";
    return false;
}

Game::Game() = default;
Game::~Game() {
    if (impl_) impl_->stop();
}

bool Game::supported(VkFormat depthFormat) const {
    VkFormatProperties properties{};
    impl_->GetPhysicalDeviceFormatProperties(impl_->physical, depthFormat, &properties);
    return properties.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT;
}

bool Game::start(int width, int height, VkFormat depthFormat, bool tapped, std::string& error) {
    impl_ = std::make_unique<Impl>();
    Impl& g = *impl_;
    g.width = width;
    g.height = height;
    g.tapped = tapped;
    auto fail = [&](const char* what) {
        error = what;
        return false;
    };
    void* library = dlopen("/system/lib64/libvulkan.so", RTLD_NOW);
    if (!library) library = dlopen("libvulkan.so", RTLD_NOW);
    if (!library) return fail("no libvulkan.so");
    const auto instanceProc = reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(library, "vkGetInstanceProcAddr"));
    VkApplicationInfo app{};
    app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    app.apiVersion = VK_API_VERSION_1_1;
    VkInstanceCreateInfo instanceInfo{};
    instanceInfo.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    instanceInfo.pApplicationInfo = &app;
    if (reinterpret_cast<PFN_vkCreateInstance>(instanceProc(nullptr, "vkCreateInstance"))(&instanceInfo, nullptr,
                                                                                          &g.instance) != VK_SUCCESS)
        return fail("vkCreateInstance");
#define GAME_LOAD(name)                                                            \
    g.name = reinterpret_cast<PFN_vk##name>(instanceProc(g.instance, "vk" #name)); \
    if (!g.name) return fail("vk" #name);
    GAME_INSTANCE_API(GAME_LOAD)
#undef GAME_LOAD
    uint32_t count = 1;
    g.EnumeratePhysicalDevices(g.instance, &count, &g.physical);
    if (!count) return fail("no Vulkan device");
    g.GetPhysicalDeviceMemoryProperties(g.physical, &g.memory);
    VkPhysicalDeviceProperties properties{};
    g.GetPhysicalDeviceProperties(g.physical, &properties);
    g.timestampNs = properties.limits.timestampPeriod;

    const float priority = 1;
    VkDeviceQueueCreateInfo queueInfo{};
    queueInfo.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
    queueInfo.queueCount = 1;
    queueInfo.pQueuePriorities = &priority;
    VkDeviceCreateInfo deviceInfo{};
    deviceInfo.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    deviceInfo.queueCreateInfoCount = 1;
    deviceInfo.pQueueCreateInfos = &queueInfo;
    const VkResult created = tapped ? robian::scene_capture::createDevice(&plainDevice, g.CreateDevice, g.physical,
                                                                      &deviceInfo, nullptr, &g.device)
                                    : g.CreateDevice(g.physical, &deviceInfo, nullptr, &g.device);
    if (created != VK_SUCCESS) return fail("vkCreateDevice");
#define GAME_LOAD(name)                                                                   \
    {                                                                                     \
        void* found = reinterpret_cast<void*>(g.GetDeviceProcAddr(g.device, "vk" #name)); \
        if (tapped) found = robian::scene_capture::route("vk" #name, found);                  \
        g.name = reinterpret_cast<PFN_vk##name>(found);                                   \
        if (!g.name) return fail("vk" #name);                                             \
    }
    GAME_DEVICE_API(GAME_LOAD)
#undef GAME_LOAD
    g.GetDeviceQueue(g.device, 0, 0, &g.queue);

    g.depthFormat = depthFormat;
    g.stencil = depthFormat != VK_FORMAT_D16_UNORM && depthFormat != VK_FORMAT_D32_SFLOAT &&
                depthFormat != VK_FORMAT_X8_D24_UNORM_PACK32;
    if (!g.createPass(depthFormat, false, g.scenePass) || !g.createPass(depthFormat, true, g.hudPass))
        return fail("render passes");
    if (!g.createTargets()) return fail("images");

    VkCommandPoolCreateInfo pool{};
    pool.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    pool.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    g.CreateCommandPool(g.device, &pool, nullptr, &g.pool);
    VkCommandBufferAllocateInfo buffers{};
    buffers.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    buffers.commandPool = g.pool;
    buffers.commandBufferCount = kFrames * 2;
    g.AllocateCommandBuffers(g.device, &buffers, g.commands);
    VkFenceCreateInfo fence{};
    fence.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    fence.flags = VK_FENCE_CREATE_SIGNALED_BIT;
    for (VkFence& f : g.fences) g.CreateFence(g.device, &fence, nullptr, &f);
    VkQueryPoolCreateInfo queries{};
    queries.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
    queries.queryType = VK_QUERY_TYPE_TIMESTAMP;
    queries.queryCount = kFrames * 2;
    g.CreateQueryPool(g.device, &queries, nullptr, &g.queries);

    VkBufferCreateInfo buffer{};
    buffer.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    buffer.size = VkDeviceSize(width) * VkDeviceSize(height) * 4;
    buffer.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    g.CreateBuffer(g.device, &buffer, nullptr, &g.readback);
    VkMemoryRequirements needs{};
    g.GetBufferMemoryRequirements(g.device, g.readback, &needs);
    VkMemoryAllocateInfo allocation{};
    allocation.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    allocation.allocationSize = needs.size;
    allocation.memoryTypeIndex =
        g.memoryType(needs.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if (g.AllocateMemory(g.device, &allocation, nullptr, &g.readbackMemory) != VK_SUCCESS ||
        g.BindBufferMemory(g.device, g.readback, g.readbackMemory, 0) != VK_SUCCESS ||
        g.MapMemory(g.device, g.readbackMemory, 0, VK_WHOLE_SIZE, 0, &g.mapped) != VK_SUCCESS)
        return fail("readback buffer");
    return true;
}

bool Game::frame(int index, Kind kind, std::string& error) {
    Impl& g = *impl_;
    const int slot = index % kFrames;
    g.WaitForFences(g.device, 1, &g.fences[slot], VK_TRUE, 2000000000ULL);
    g.ResetFences(g.device, 1, &g.fences[slot]);
    VkCommandBuffer cmd = g.commands[slot];
    VkCommandBufferBeginInfo begin{};
    begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    g.BeginCommandBuffer(cmd, &begin);
    g.CmdResetQueryPool(cmd, g.queries, uint32_t(slot * 2), 2);
    g.CmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, g.queries, uint32_t(slot * 2));

    VkClearValue clears[2]{};
    for (int c = 0; c < 4; ++c) clears[0].color.float32[c] = float((kSky >> (8 * c)) & 255u) / 255.f;
    VkRenderPassBeginInfo pass{};
    pass.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    pass.renderPass = g.scenePass;
    pass.framebuffer = g.target;
    pass.renderArea.extent = {uint32_t(g.width), uint32_t(g.height)};
    clears[1].depthStencil.depth = farthest;
    pass.clearValueCount = 2;
    pass.pClearValues = clears;
    g.CmdBeginRenderPass(cmd, &pass, VK_SUBPASS_CONTENTS_INLINE);
    g.fill(cmd, sceneOf(index, g.width, g.height), true);
    g.CmdEndRenderPass(cmd);
    if (kind == Split) {
        g.EndCommandBuffer(cmd);
        cmd = g.commands[kFrames + slot];
        g.BeginCommandBuffer(cmd, &begin);
    }
    if (kind != Menu) {
        pass.renderPass = g.hudPass;
        pass.clearValueCount = 0;
        g.CmdBeginRenderPass(cmd, &pass, VK_SUBPASS_CONTENTS_INLINE);
        g.fill(cmd, hudOf(index, g.width, g.height), false);
        g.CmdEndRenderPass(cmd);
    }
    if (kind != Uncopied) {
        g.barrier(cmd, g.color.image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        g.barrier(cmd, g.screens[slot].image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        VkImageCopy whole{};
        whole.srcSubresource = whole.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        whole.extent = {uint32_t(g.width), uint32_t(g.height), 1};
        g.CmdCopyImage(cmd, g.color.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, g.screens[slot].image,
                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &whole);
        g.CmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, g.queries, uint32_t(slot * 2 + 1));
        g.barrier(cmd, g.screens[slot].image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                  VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        VkBufferImageCopy back{};
        back.imageSubresource = whole.srcSubresource;
        back.imageExtent = whole.extent;
        g.CmdCopyImageToBuffer(cmd, g.screens[slot].image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, g.readback, 1, &back);
    } else
        g.CmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, g.queries, uint32_t(slot * 2 + 1));
    g.EndCommandBuffer(cmd);

    VkSubmitInfo submit{};
    submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    const VkCommandBuffer both[] = {g.commands[slot], g.commands[kFrames + slot]};
    submit.commandBufferCount = kind == Split ? 2 : 1;
    submit.pCommandBuffers = both;
    if (g.QueueSubmit(g.queue, 1, &submit, g.fences[slot]) != VK_SUCCESS) {
        error = "vkQueueSubmit";
        return false;
    }
    if (g.tapped && kind != Unpresented && kind != Uncopied) {
        const VkSwapchainKHR chain = swapchainHandle();
        const uint32_t image = uint32_t(slot);
        VkPresentInfoKHR present{};
        present.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
        present.swapchainCount = 1;
        present.pSwapchains = &chain;
        present.pImageIndices = &image;
        robian::scene_capture::presenting(present, nowNs());
    }
    return true;
}

double Game::finish(int index) {
    Impl& g = *impl_;
    const int slot = index % kFrames;
    g.WaitForFences(g.device, 1, &g.fences[slot], VK_TRUE, 2000000000ULL);
    uint64_t stamps[2]{};
    g.GetQueryPoolResults(g.device, g.queries, uint32_t(slot * 2), 2, sizeof(stamps), stamps, 8,
                          VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT);
    return double(stamps[1] - stamps[0]) * double(g.timestampNs) / 1e6;
}

const std::vector<uint32_t>& Game::screen() {
    Impl& g = *impl_;
    g.DeviceWaitIdle(g.device);
    g.pixels.resize(size_t(g.width) * size_t(g.height));
    std::memcpy(g.pixels.data(), g.mapped, g.pixels.size() * 4);
    return g.pixels;
}

}  // namespace scenecapture_test
