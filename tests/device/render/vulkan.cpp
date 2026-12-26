// A game drawn with Vulkan, through the system's loader or a second copy of it.
#include "render.h"
#include <vulkan/vulkan.h>
#include <vulkan/vulkan_android.h>
#include <android/dlext.h>
#include <dlfcn.h>
#include <sys/mman.h>
#include <unistd.h>
#include <algorithm>
#include <cstring>
#include <fstream>
#include <iterator>

namespace render {
namespace {
#if defined(__LP64__)
constexpr char kLoader[] = "/system/lib64/libvulkan.so";
#else
constexpr char kLoader[] = "/system/lib/libvulkan.so";
#endif

// As adrenotools does: the same file under another name, so the linker loads it again.
void* loaderCopy() {
    std::ifstream file(kLoader, std::ios::binary);
    std::string data((std::istreambuf_iterator<char>(file)), {});
    const std::string name("\0libvulkan.so\0", 14);
    for (size_t at = 0; (at = data.find(name, at)) != std::string::npos; ++at) data[at + 9] = '7';
    const int memory = int(memfd_create("private-vulkan", 0));
    if (memory < 0 || write(memory, data.data(), data.size()) != ssize_t(data.size())) return nullptr;
    android_dlextinfo info{};
    info.flags = ANDROID_DLEXT_USE_LIBRARY_FD;
    info.library_fd = memory;
    return android_dlopen_ext("libvulka7.so", RTLD_NOW | RTLD_LOCAL, &info);
}

#define INSTANCE_CALLS(X)                                                                   \
    X(EnumeratePhysicalDevices)                                                             \
    X(CreateDevice)                                                                         \
    X(GetDeviceProcAddr) X(CreateAndroidSurfaceKHR) X(DestroySurfaceKHR) X(DestroyInstance) \
        X(GetPhysicalDeviceProperties) X(GetPhysicalDeviceSurfaceCapabilitiesKHR)
#define DEVICE_CALLS(X)                                                                                         \
    X(GetDeviceQueue)                                                                                           \
    X(CreateSwapchainKHR)                                                                                       \
    X(DestroySwapchainKHR) X(GetSwapchainImagesKHR) X(AcquireNextImageKHR) X(QueuePresentKHR) X(QueueSubmit)    \
        X(DeviceWaitIdle) X(DestroyDevice) X(CreateCommandPool) X(DestroyCommandPool) X(AllocateCommandBuffers) \
            X(BeginCommandBuffer) X(EndCommandBuffer) X(CreateSemaphore) X(DestroySemaphore) X(CreateFence)     \
                X(DestroyFence) X(WaitForFences) X(ResetFences) X(CreateRenderPass) X(DestroyRenderPass)        \
                    X(CreateImageView) X(DestroyImageView) X(CreateFramebuffer) X(DestroyFramebuffer)           \
                        X(CmdBeginRenderPass) X(CmdEndRenderPass) X(CmdClearAttachments)

class VulkanGame final : public Game {
public:
    explicit VulkanGame(bool copy) : copy_(copy) {}

    bool start(ANativeWindow* window) override {
        static void* const own = copy_ ? loaderCopy() : dlopen("libvulkan.so", RTLD_NOW);
        if (!own) return fail("no Vulkan loader", 0);
        auto resolve = reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(own, "vkGetInstanceProcAddr"));
        auto create = reinterpret_cast<PFN_vkCreateInstance>(resolve(nullptr, "vkCreateInstance"));
        const char* instanceExtensions[] = {VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_ANDROID_SURFACE_EXTENSION_NAME};
        VkApplicationInfo application{VK_STRUCTURE_TYPE_APPLICATION_INFO};
        application.apiVersion = VK_API_VERSION_1_1;
        VkInstanceCreateInfo instance{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
        instance.pApplicationInfo = &application;
        instance.enabledExtensionCount = 2;
        instance.ppEnabledExtensionNames = instanceExtensions;
        if (VkResult result = create(&instance, nullptr, &instance_)) return fail("vkCreateInstance", result);
#define LOAD(name) \
    if (!(name = reinterpret_cast<PFN_vk##name>(resolve(instance_, "vk" #name)))) return fail("no vk" #name, 0);
        INSTANCE_CALLS(LOAD)
#undef LOAD
        uint32_t count = 1;
        EnumeratePhysicalDevices(instance_, &count, &physical_);
        if (!count) return fail("no Vulkan device", 0);
        VkPhysicalDeviceProperties properties{};
        GetPhysicalDeviceProperties(physical_, &properties);
        gpu = properties.deviceName;
        version = std::to_string(VK_VERSION_MAJOR(properties.apiVersion)) + "." +
                  std::to_string(VK_VERSION_MINOR(properties.apiVersion));
        const float priority = 1;
        VkDeviceQueueCreateInfo queue{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
        queue.queueCount = 1;
        queue.pQueuePriorities = &priority;
        const char* swapchainExtension = VK_KHR_SWAPCHAIN_EXTENSION_NAME;
        VkDeviceCreateInfo device{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
        device.queueCreateInfoCount = 1;
        device.pQueueCreateInfos = &queue;
        device.enabledExtensionCount = 1;
        device.ppEnabledExtensionNames = &swapchainExtension;
        if (VkResult result = CreateDevice(physical_, &device, nullptr, &device_))
            return fail("vkCreateDevice", result);
#define LOAD(name) \
    if (!(name = reinterpret_cast<PFN_vk##name>(GetDeviceProcAddr(device_, "vk" #name)))) return fail("no vk" #name, 0);
        DEVICE_CALLS(LOAD)
#undef LOAD
        GetDeviceQueue(device_, 0, 0, &queue_);
        VkAndroidSurfaceCreateInfoKHR surface{VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR};
        surface.window = window;
        window_ = window;
        if (VkResult result = CreateAndroidSurfaceKHR(instance_, &surface, nullptr, &surface_))
            return fail("vkCreateAndroidSurfaceKHR", result);
        VkCommandPoolCreateInfo pool{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        pool.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        CreateCommandPool(device_, &pool, nullptr, &pool_);
        VkCommandBufferAllocateInfo commands{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        commands.commandPool = pool_;
        commands.commandBufferCount = 1;
        AllocateCommandBuffers(device_, &commands, &commands_);
        VkSemaphoreCreateInfo semaphore{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        CreateSemaphore(device_, &semaphore, nullptr, &acquired_);
        VkFenceCreateInfo fence{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        CreateFence(device_, &fence, nullptr, &done_);
        VkAttachmentDescription attachment{};
        attachment.format = VK_FORMAT_R8G8B8A8_UNORM;
        attachment.samples = VK_SAMPLE_COUNT_1_BIT;
        attachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        attachment.finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        const VkAttachmentReference reference{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        VkSubpassDescription subpass{};
        subpass.colorAttachmentCount = 1;
        subpass.pColorAttachments = &reference;
        VkSubpassDependency before{VK_SUBPASS_EXTERNAL,
                                   0,
                                   VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                                   VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                                   0,
                                   VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                                   0};
        VkRenderPassCreateInfo pass{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
        pass.attachmentCount = 1;
        pass.pAttachments = &attachment;
        pass.subpassCount = 1;
        pass.pSubpasses = &subpass;
        pass.dependencyCount = 1;
        pass.pDependencies = &before;
        if (VkResult result = CreateRenderPass(device_, &pass, nullptr, &pass_))
            return fail("vkCreateRenderPass", result);
        return openSwapchain();
    }

    bool draw(int frame) override {
        // As winit tells a wgpu game of its new size.
        if (byWindow && (ANativeWindow_getWidth(window_) > ANativeWindow_getHeight(window_)) != (width > height) &&
            !openSwapchain())
            return false;
        uint32_t index = 0;
        VkResult result = AcquireNextImageKHR(device_, swapchain_, 1000000000ull, acquired_, VK_NULL_HANDLE, &index);
        if (result == VK_ERROR_OUT_OF_DATE_KHR) return openSwapchain();
        if (result < 0 || result == VK_TIMEOUT) return fail("vkAcquireNextImageKHR", result);
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        BeginCommandBuffer(commands_, &begin);
        VkClearValue black{};
        VkRenderPassBeginInfo pass{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
        pass.renderPass = pass_;
        pass.framebuffer = targets_[index].framebuffer;
        pass.renderArea.extent = extent_;
        pass.clearValueCount = 1;
        pass.pClearValues = &black;
        CmdBeginRenderPass(commands_, &pass, VK_SUBPASS_CONTENTS_INLINE);
        for (const Rect& rect : scene(frame)) {
            VkClearAttachment color{VK_IMAGE_ASPECT_COLOR_BIT,
                                    0,
                                    {{{rect.color.r / 255.f, rect.color.g / 255.f, rect.color.b / 255.f, 1.f}}}};
            const int x0 = int(rect.x0 * extent_.width + .5f), x1 = int(rect.x1 * extent_.width + .5f);
            const int y0 = int(rect.y0 * extent_.height + .5f), y1 = int(rect.y1 * extent_.height + .5f);
            if (x1 <= x0 || y1 <= y0) continue;
            const VkClearRect area{{{x0, y0}, {uint32_t(x1 - x0), uint32_t(y1 - y0)}}, 0, 1};
            CmdClearAttachments(commands_, 1, &color, 1, &area);
        }
        CmdEndRenderPass(commands_);
        EndCommandBuffer(commands_);
        const VkPipelineStageFlags stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        submit.waitSemaphoreCount = 1;
        submit.pWaitSemaphores = &acquired_;
        submit.pWaitDstStageMask = &stage;
        submit.commandBufferCount = 1;
        submit.pCommandBuffers = &commands_;
        submit.signalSemaphoreCount = 1;
        submit.pSignalSemaphores = &targets_[index].drawn;
        if ((result = QueueSubmit(queue_, 1, &submit, done_))) return fail("vkQueueSubmit", result);
        WaitForFences(device_, 1, &done_, VK_TRUE, UINT64_MAX);
        ResetFences(device_, 1, &done_);
        VkPresentInfoKHR present{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
        present.waitSemaphoreCount = 1;
        present.pWaitSemaphores = &targets_[index].drawn;
        present.swapchainCount = 1;
        present.pSwapchains = &swapchain_;
        present.pImageIndices = &index;
        result = QueuePresentKHR(queue_, &present);
        if (result == VK_ERROR_OUT_OF_DATE_KHR || result == VK_SUBOPTIMAL_KHR)
            return ++reopened_ < 5 ? openSwapchain() : true;
        return result == VK_SUCCESS || fail("vkQueuePresentKHR", result);
    }

    void stop() override {
        if (!device_) return;
        DeviceWaitIdle(device_);
        closeTargets();
        DestroySwapchainKHR(device_, swapchain_, nullptr);
        DestroyRenderPass(device_, pass_, nullptr);
        DestroySemaphore(device_, acquired_, nullptr);
        DestroyFence(device_, done_, nullptr);
        DestroyCommandPool(device_, pool_, nullptr);
        DestroyDevice(device_, nullptr);
        DestroySurfaceKHR(instance_, surface_, nullptr);
        DestroyInstance(instance_, nullptr);
        device_ = VK_NULL_HANDLE;
        swapchain_ = VK_NULL_HANDLE;
    }

private:
    struct Target {
        VkImageView view;
        VkFramebuffer framebuffer;
        VkSemaphore drawn;
    };

    bool fail(const char* what, int code) {
        if (error.empty()) error = std::string(what) + " (" + std::to_string(code) + ")";
        return false;
    }
    void closeTargets() {
        for (const Target& target : targets_) {
            DestroyFramebuffer(device_, target.framebuffer, nullptr);
            DestroyImageView(device_, target.view, nullptr);
            DestroySemaphore(device_, target.drawn, nullptr);
        }
        targets_.clear();
    }
    bool openSwapchain() {
        DeviceWaitIdle(device_);
        closeTargets();
        VkSurfaceCapabilitiesKHR able{};
        if (VkResult result = GetPhysicalDeviceSurfaceCapabilitiesKHR(physical_, surface_, &able))
            return fail("surface capabilities", result);
        extent_ = able.currentExtent;
        if (byWindow) extent_ = {uint32_t(ANativeWindow_getWidth(window_)), uint32_t(ANativeWindow_getHeight(window_))};
        if (byArguments) extent_ = {uint32_t(displayWidth), uint32_t(displayHeight)};
        width = int(extent_.width);
        height = int(extent_.height);
        VkSwapchainCreateInfoKHR info{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
        info.surface = surface_;
        info.minImageCount = std::max(3u, able.minImageCount);
        info.imageFormat = VK_FORMAT_R8G8B8A8_UNORM;
        info.imageExtent = extent_;
        info.imageArrayLayers = 1;
        info.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
        info.preTransform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
        info.compositeAlpha = (able.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR)
                                  ? VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR
                                  : VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;
        info.presentMode = VK_PRESENT_MODE_FIFO_KHR;
        info.oldSwapchain = swapchain_;
        VkSwapchainKHR next = VK_NULL_HANDLE;
        const VkResult result = CreateSwapchainKHR(device_, &info, nullptr, &next);
        if (swapchain_) DestroySwapchainKHR(device_, swapchain_, nullptr);
        swapchain_ = next;
        if (result) return fail("vkCreateSwapchainKHR", result);
        uint32_t count = 0;
        GetSwapchainImagesKHR(device_, swapchain_, &count, nullptr);
        std::vector<VkImage> images(count);
        GetSwapchainImagesKHR(device_, swapchain_, &count, images.data());
        for (VkImage image : images) {
            Target target{};
            VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
            view.image = image;
            view.viewType = VK_IMAGE_VIEW_TYPE_2D;
            view.format = VK_FORMAT_R8G8B8A8_UNORM;
            view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            if (VkResult bad = CreateImageView(device_, &view, nullptr, &target.view))
                return fail("vkCreateImageView", bad);
            VkFramebufferCreateInfo framebuffer{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
            framebuffer.renderPass = pass_;
            framebuffer.attachmentCount = 1;
            framebuffer.pAttachments = &target.view;
            framebuffer.width = extent_.width;
            framebuffer.height = extent_.height;
            framebuffer.layers = 1;
            if (VkResult bad = CreateFramebuffer(device_, &framebuffer, nullptr, &target.framebuffer))
                return fail("vkCreateFramebuffer", bad);
            VkSemaphoreCreateInfo semaphore{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
            CreateSemaphore(device_, &semaphore, nullptr, &target.drawn);
            targets_.push_back(target);
        }
        return true;
    }

    const bool copy_;
    ANativeWindow* window_ = nullptr;
    int reopened_ = 0;
#define MEMBER(name) PFN_vk##name name = nullptr;
    INSTANCE_CALLS(MEMBER)
    DEVICE_CALLS(MEMBER)
#undef MEMBER
    VkInstance instance_ = VK_NULL_HANDLE;
    VkPhysicalDevice physical_ = VK_NULL_HANDLE;
    VkDevice device_ = VK_NULL_HANDLE;
    VkQueue queue_ = VK_NULL_HANDLE;
    VkSurfaceKHR surface_ = VK_NULL_HANDLE;
    VkSwapchainKHR swapchain_ = VK_NULL_HANDLE;
    VkRenderPass pass_ = VK_NULL_HANDLE;
    VkCommandPool pool_ = VK_NULL_HANDLE;
    VkCommandBuffer commands_ = VK_NULL_HANDLE;
    VkSemaphore acquired_ = VK_NULL_HANDLE;
    VkFence done_ = VK_NULL_HANDLE;
    VkExtent2D extent_{};
    std::vector<Target> targets_;
};
}  // namespace

std::unique_ptr<Game> vulkanGame(bool copy) { return std::make_unique<VulkanGame>(copy); }
}  // namespace render
