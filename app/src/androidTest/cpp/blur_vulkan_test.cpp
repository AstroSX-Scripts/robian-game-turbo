#define VK_USE_PLATFORM_ANDROID_KHR
#include <vulkan/vulkan.h>
#include <android/native_window_jni.h>
#include <jni.h>
#include <cstring>
#include <stdexcept>
#include <vector>

namespace {
void checked(VkResult result, const char* call) {
    if (result != VK_SUCCESS && result != VK_SUBOPTIMAL_KHR)
        throw std::runtime_error(std::string(call) + " result " + std::to_string(result));
}
#define okay(call) checked(call, #call)
struct Renderer {
    ANativeWindow* window = nullptr;
    VkInstance instance = VK_NULL_HANDLE;
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    VkPhysicalDevice physical = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    VkQueue queue = VK_NULL_HANDLE;
    VkSwapchainKHR chain = VK_NULL_HANDLE;
    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandBuffer command = VK_NULL_HANDLE;
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    void* mapped = nullptr;
    VkSemaphore acquired = VK_NULL_HANDLE;
    std::vector<VkSemaphore> rendered;
    std::vector<VkImage> images;
    VkFence fence = VK_NULL_HANDLE;
    VkExtent2D extent{};
    std::vector<bool> presented;
    uint32_t memoryType(uint32_t bits, VkMemoryPropertyFlags flags) {
        VkPhysicalDeviceMemoryProperties properties{};
        vkGetPhysicalDeviceMemoryProperties(physical, &properties);
        for (uint32_t i = 0; i < properties.memoryTypeCount; ++i)
            if ((bits & (1u << i)) && (properties.memoryTypes[i].propertyFlags & flags) == flags) return i;
        throw std::runtime_error("No host-coherent memory");
    }
    void initialize(JNIEnv* env, jobject javaSurface) {
        window = ANativeWindow_fromSurface(env, javaSurface);
        const char* extensions[] = {VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_ANDROID_SURFACE_EXTENSION_NAME};
        VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
        app.apiVersion = VK_API_VERSION_1_0;
        VkInstanceCreateInfo instanceInfo{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
        instanceInfo.pApplicationInfo = &app;
        instanceInfo.enabledExtensionCount = 2;
        instanceInfo.ppEnabledExtensionNames = extensions;
        okay(vkCreateInstance(&instanceInfo, nullptr, &instance));
        VkAndroidSurfaceCreateInfoKHR android{VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR};
        android.window = window;
        okay(vkCreateAndroidSurfaceKHR(instance, &android, nullptr, &surface));
        uint32_t count = 0;
        okay(vkEnumeratePhysicalDevices(instance, &count, nullptr));
        std::vector<VkPhysicalDevice> gpus(count);
        okay(vkEnumeratePhysicalDevices(instance, &count, gpus.data()));
        uint32_t family = UINT32_MAX;
        for (auto gpu : gpus) {
            uint32_t size = 0;
            vkGetPhysicalDeviceQueueFamilyProperties(gpu, &size, nullptr);
            std::vector<VkQueueFamilyProperties> families(size);
            vkGetPhysicalDeviceQueueFamilyProperties(gpu, &size, families.data());
            for (uint32_t i = 0; i < size; ++i) {
                VkBool32 supports = VK_FALSE;
                okay(vkGetPhysicalDeviceSurfaceSupportKHR(gpu, i, surface, &supports));
                if (supports && (families[i].queueFlags & (VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT)) ==
                                    (VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT)) {
                    physical = gpu;
                    family = i;
                    break;
                }
            }
            if (physical) break;
        }
        if (!physical) throw std::runtime_error("No graphics/compute/present queue");
        float priority = 1;
        VkDeviceQueueCreateInfo queueInfo{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
        queueInfo.queueFamilyIndex = family;
        queueInfo.queueCount = 1;
        queueInfo.pQueuePriorities = &priority;
        const char* swapExtension = VK_KHR_SWAPCHAIN_EXTENSION_NAME;
        VkDeviceCreateInfo info{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
        info.queueCreateInfoCount = 1;
        info.pQueueCreateInfos = &queueInfo;
        info.enabledExtensionCount = 1;
        info.ppEnabledExtensionNames = &swapExtension;
        okay(vkCreateDevice(physical, &info, nullptr, &device));
        vkGetDeviceQueue(device, family, 0, &queue);
        VkSurfaceCapabilitiesKHR caps{};
        okay(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physical, surface, &caps));
        extent = caps.currentExtent;
        uint32_t formatsCount = 0;
        okay(vkGetPhysicalDeviceSurfaceFormatsKHR(physical, surface, &formatsCount, nullptr));
        std::vector<VkSurfaceFormatKHR> formats(formatsCount);
        okay(vkGetPhysicalDeviceSurfaceFormatsKHR(physical, surface, &formatsCount, formats.data()));
        VkSurfaceFormatKHR chosen{};
        bool found = false;
        for (auto f : formats)
            if (f.format == VK_FORMAT_R8G8B8A8_UNORM) {
                chosen = f;
                found = true;
                break;
            }
        if (!found) throw std::runtime_error("RGBA8 swapchain unavailable");
        VkSwapchainCreateInfoKHR swap{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
        swap.surface = surface;
        swap.minImageCount = caps.minImageCount;
        swap.imageFormat = chosen.format;
        swap.imageColorSpace = chosen.colorSpace;
        swap.imageExtent = extent;
        swap.imageArrayLayers = 1;
        swap.imageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        swap.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
        swap.preTransform = caps.currentTransform;
        swap.compositeAlpha = (caps.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR)
                                  ? VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR
                                  : VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;
        swap.presentMode = VK_PRESENT_MODE_FIFO_KHR;
        swap.clipped = VK_TRUE;
        okay(vkCreateSwapchainKHR(device, &swap, nullptr, &chain));
        count = 0;
        okay(vkGetSwapchainImagesKHR(device, chain, &count, nullptr));
        images.resize(count);
        okay(vkGetSwapchainImagesKHR(device, chain, &count, images.data()));
        presented.resize(count, false);
        VkCommandPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        poolInfo.queueFamilyIndex = family;
        poolInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        okay(vkCreateCommandPool(device, &poolInfo, nullptr, &pool));
        VkCommandBufferAllocateInfo allocate{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        allocate.commandPool = pool;
        allocate.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        allocate.commandBufferCount = 1;
        okay(vkAllocateCommandBuffers(device, &allocate, &command));
        VkBufferCreateInfo bufferInfo{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        bufferInfo.size = VkDeviceSize(extent.width) * extent.height * 4;
        bufferInfo.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
        okay(vkCreateBuffer(device, &bufferInfo, nullptr, &buffer));
        VkMemoryRequirements requirements{};
        vkGetBufferMemoryRequirements(device, buffer, &requirements);
        VkMemoryAllocateInfo mem{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        mem.allocationSize = requirements.size;
        mem.memoryTypeIndex = memoryType(requirements.memoryTypeBits,
                                         VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        okay(vkAllocateMemory(device, &mem, nullptr, &memory));
        okay(vkBindBufferMemory(device, buffer, memory, 0));
        okay(vkMapMemory(device, memory, 0, VK_WHOLE_SIZE, 0, &mapped));
        VkSemaphoreCreateInfo semaphore{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        okay(vkCreateSemaphore(device, &semaphore, nullptr, &acquired));
        rendered.resize(count);
        for (auto& s : rendered) okay(vkCreateSemaphore(device, &semaphore, nullptr, &s));
        VkFenceCreateInfo fenceInfo{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        fenceInfo.flags = VK_FENCE_CREATE_SIGNALED_BIT;
        okay(vkCreateFence(device, &fenceInfo, nullptr, &fence));
    }
    void draw(unsigned offset) {
        okay(vkWaitForFences(device, 1, &fence, VK_TRUE, UINT64_MAX));
        auto pixels = static_cast<uint8_t*>(mapped);
        for (uint32_t y = 0; y < extent.height; ++y)
            for (uint32_t x = 0; x < extent.width; ++x) {
                size_t at = (y * extent.width + x) * 4;
                uint8_t color = (((x + offset) / 8 + y / 8) & 1) ? 255 : 0;
                pixels[at] = pixels[at + 1] = pixels[at + 2] = color;
                pixels[at + 3] = 255;
            }
        uint32_t index = 0;
        okay(vkAcquireNextImageKHR(device, chain, 5000000000, acquired, VK_NULL_HANDLE, &index));
        okay(vkResetCommandBuffer(command, 0));
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        okay(vkBeginCommandBuffer(command, &begin));
        VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        barrier.oldLayout = presented[index] ? VK_IMAGE_LAYOUT_PRESENT_SRC_KHR : VK_IMAGE_LAYOUT_UNDEFINED;
        barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.image = images[index];
        barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr,
                             0, nullptr, 1, &barrier);
        VkBufferImageCopy copy{};
        copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        copy.imageExtent = {extent.width, extent.height, 1};
        vkCmdCopyBufferToImage(command, buffer, images[index], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
        barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        barrier.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.dstAccessMask = 0;
        vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr,
                             0, nullptr, 1, &barrier);
        okay(vkEndCommandBuffer(command));
        okay(vkResetFences(device, 1, &fence));
        VkPipelineStageFlags stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
        VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        submit.waitSemaphoreCount = 1;
        submit.pWaitSemaphores = &acquired;
        submit.pWaitDstStageMask = &stage;
        submit.commandBufferCount = 1;
        submit.pCommandBuffers = &command;
        submit.signalSemaphoreCount = 1;
        submit.pSignalSemaphores = &rendered[index];
        okay(vkQueueSubmit(queue, 1, &submit, fence));
        VkPresentInfoKHR present{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
        present.swapchainCount = 1;
        present.pSwapchains = &chain;
        present.pImageIndices = &index;
        present.waitSemaphoreCount = 1;
        present.pWaitSemaphores = &rendered[index];
        okay(vkQueuePresentKHR(queue, &present));
        okay(vkQueueWaitIdle(queue));
        presented[index] = true;
    }
    ~Renderer() {
        if (device) {
            vkDeviceWaitIdle(device);
            if (mapped) vkUnmapMemory(device, memory);
            if (buffer) vkDestroyBuffer(device, buffer, nullptr);
            if (memory) vkFreeMemory(device, memory, nullptr);
            if (fence) vkDestroyFence(device, fence, nullptr);
            if (acquired) vkDestroySemaphore(device, acquired, nullptr);
            for (auto s : rendered)
                if (s) vkDestroySemaphore(device, s, nullptr);
            if (pool) vkDestroyCommandPool(device, pool, nullptr);
            if (chain) vkDestroySwapchainKHR(device, chain, nullptr);
            vkDestroyDevice(device, nullptr);
        }
        if (surface) vkDestroySurfaceKHR(instance, surface, nullptr);
        if (instance) vkDestroyInstance(instance, nullptr);
        if (window) ANativeWindow_release(window);
    }
};
void fail(JNIEnv* env, const std::exception& e) {
    env->ThrowNew(env->FindClass("java/lang/IllegalStateException"), e.what());
}
}  // namespace
extern "C" JNIEXPORT jlong JNICALL
Java_com_yassernull_robiangameturbo_VirtualMotionBlurTest_createVulkan(JNIEnv* env, jobject, jobject surface) {
    auto renderer = new Renderer();
    try {
        renderer->initialize(env, surface);
        return reinterpret_cast<jlong>(renderer);
    } catch (const std::exception& e) {
        delete renderer;
        fail(env, e);
        return 0;
    }
}
extern "C" JNIEXPORT void JNICALL Java_com_yassernull_robiangameturbo_VirtualMotionBlurTest_drawVulkan(JNIEnv* env,
                                                                                                       jobject,
                                                                                                       jlong handle,
                                                                                                       jint offset) {
    try {
        reinterpret_cast<Renderer*>(handle)->draw(offset);
    } catch (const std::exception& e) {
        fail(env, e);
    }
}
extern "C" JNIEXPORT void JNICALL
Java_com_yassernull_robiangameturbo_VirtualMotionBlurTest_destroyVulkan(JNIEnv*, jobject, jlong handle) {
    delete reinterpret_cast<Renderer*>(handle);
}
