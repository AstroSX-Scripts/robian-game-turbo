#include "state.h"
#include "../device.h"
#include "../runtime.h"
#include "../../hooks.h"
#include "../../settings.h"
#include "../../log.h"
#include <algorithm>
#include <cstring>

namespace rtx::lsfg::gles {
bool Gpu::create(VkExtent2D extent) {
    auto &loader = api();
    uint32_t version = VK_API_VERSION_1_0;
    auto instanceVersion = reinterpret_cast<PFN_vkEnumerateInstanceVersion>(findOriginalSymbol("libvulkan.so", "vkEnumerateInstanceVersion"));
    if (instanceVersion) instanceVersion(&version);
    if (version < VK_API_VERSION_1_1) return false;
    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.pApplicationName = "Root Game Turbo EGL LSFG"; app.apiVersion = std::min(version, VK_API_VERSION_1_3);
    VkInstanceCreateInfo info{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO}; info.pApplicationInfo = &app;
    auto createInstance = reinterpret_cast<PFN_vkCreateInstance>(findOriginalSymbol("libvulkan.so", "vkCreateInstance"));
    DestroyInstance = reinterpret_cast<PFN_vkDestroyInstance>(findOriginalSymbol("libvulkan.so", "vkDestroyInstance"));
    DestroyDevice = reinterpret_cast<PFN_vkDestroyDevice>(findOriginalSymbol("libvulkan.so", "vkDestroyDevice"));
    auto createDevice = reinterpret_cast<PFN_vkCreateDevice>(findOriginalSymbol("libvulkan.so", "vkCreateDevice"));
    if (!createInstance || !DestroyInstance || !DestroyDevice || !createDevice || createInstance(&info, nullptr, &instance) != VK_SUCCESS) return false;
#define INSTANCE(name) auto name = reinterpret_cast<PFN_vk##name>(loader.InstanceProc(instance, "vk" #name)); if (!name) return false;
    INSTANCE(EnumeratePhysicalDevices) INSTANCE(EnumerateDeviceExtensionProperties)
    INSTANCE(GetPhysicalDeviceQueueFamilyProperties) INSTANCE(GetPhysicalDeviceMemoryProperties)
    INSTANCE(GetPhysicalDeviceExternalSemaphoreProperties) INSTANCE(GetPhysicalDeviceFormatProperties)
    INSTANCE(GetPhysicalDeviceImageFormatProperties2)
#undef INSTANCE
    auto physicalProperties = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties>(findOriginalSymbol("libvulkan.so", "vkGetPhysicalDeviceProperties"));
    if (!physicalProperties) return false;
    uint32_t count = 0;
    if (EnumeratePhysicalDevices(instance, &count, nullptr) != VK_SUCCESS || !count || count > 32) return false;
    std::vector<VkPhysicalDevice> physical(count);
    if (EnumeratePhysicalDevices(instance, &count, physical.data()) != VK_SUCCESS) return false;
    const char *required[] = {VK_ANDROID_EXTERNAL_MEMORY_ANDROID_HARDWARE_BUFFER_EXTENSION_NAME,
        VK_EXT_QUEUE_FAMILY_FOREIGN_EXTENSION_NAME, VK_KHR_EXTERNAL_SEMAPHORE_FD_EXTENSION_NAME};
    for (auto candidate : physical) {
        uint32_t num = 0;
        if (EnumerateDeviceExtensionProperties(candidate, nullptr, &num, nullptr) != VK_SUCCESS || num > 4096) continue;
        std::vector<VkExtensionProperties> extensions(num);
        if (EnumerateDeviceExtensionProperties(candidate, nullptr, &num, extensions.data()) != VK_SUCCESS) continue;
        bool supported = true;
        for (const char *name : required) supported &= std::any_of(extensions.begin(), extensions.end(), [&](auto &e) { return !std::strcmp(e.extensionName, name); });
        if (!supported) continue;
        VkPhysicalDeviceExternalSemaphoreInfo semaphoreInfo{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_SEMAPHORE_INFO};
        semaphoreInfo.handleType = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT;
        VkExternalSemaphoreProperties semaphoreProperties{VK_STRUCTURE_TYPE_EXTERNAL_SEMAPHORE_PROPERTIES};
        GetPhysicalDeviceExternalSemaphoreProperties(candidate, &semaphoreInfo, &semaphoreProperties);
        auto both = VK_EXTERNAL_SEMAPHORE_FEATURE_IMPORTABLE_BIT | VK_EXTERNAL_SEMAPHORE_FEATURE_EXPORTABLE_BIT;
        if ((semaphoreProperties.externalSemaphoreFeatures & both) != both) continue;
        VkPhysicalDeviceExternalImageFormatInfo externalInfo{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_IMAGE_FORMAT_INFO};
        externalInfo.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_ANDROID_HARDWARE_BUFFER_BIT_ANDROID;
        VkPhysicalDeviceImageFormatInfo2 imageInfo{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2, &externalInfo};
        imageInfo.format = VK_FORMAT_R8G8B8A8_UNORM; imageInfo.type = VK_IMAGE_TYPE_2D; imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
        imageInfo.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        VkAndroidHardwareBufferUsageANDROID hardwareUsage{VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_USAGE_ANDROID};
        VkExternalImageFormatProperties externalProperties{VK_STRUCTURE_TYPE_EXTERNAL_IMAGE_FORMAT_PROPERTIES, &hardwareUsage};
        VkImageFormatProperties2 imageProperties{VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2, &externalProperties};
        if (GetPhysicalDeviceImageFormatProperties2(candidate, &imageInfo, &imageProperties) != VK_SUCCESS ||
            !(externalProperties.externalMemoryProperties.externalMemoryFeatures & VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT) ||
            extent.width > imageProperties.imageFormatProperties.maxExtent.width ||
            extent.height > imageProperties.imageFormatProperties.maxExtent.height) continue;
        for (VkFormat format : {VK_FORMAT_R8_UNORM, VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_R16G16B16A16_SFLOAT}) {
            VkFormatProperties props{}; GetPhysicalDeviceFormatProperties(candidate, format, &props);
            auto bits = VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
            supported &= (props.optimalTilingFeatures & bits) == bits;
        }
        VkPhysicalDeviceProperties properties{}; physicalProperties(candidate, &properties);
        if (!supported || properties.apiVersion < VK_API_VERSION_1_1 || extent.width > properties.limits.maxImageDimension2D || extent.height > properties.limits.maxImageDimension2D) continue;
        num = 0; GetPhysicalDeviceQueueFamilyProperties(candidate, &num, nullptr);
        if (!num || num > 128) continue;
        std::vector<VkQueueFamilyProperties> families(num); GetPhysicalDeviceQueueFamilyProperties(candidate, &num, families.data());
        uint32_t family = 0;
        while (family < num && (!(families[family].queueFlags & VK_QUEUE_COMPUTE_BIT) || !families[family].queueCount)) ++family;
        if (family == num) continue;
        float priority = 1.f;
        VkDeviceQueueCreateInfo queue{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
        queue.queueFamilyIndex = family; queue.queueCount = 1; queue.pQueuePriorities = &priority;
        VkDeviceCreateInfo deviceInfo{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
        deviceInfo.queueCreateInfoCount = 1; deviceInfo.pQueueCreateInfos = &queue;
        deviceInfo.enabledExtensionCount = 3; deviceInfo.ppEnabledExtensionNames = required;
        DeviceSetup setup;
        if (!prepareDevice(candidate, &deviceInfo, setup)) continue;
        auto device = std::make_shared<fg::Device>();
        if (createDevice(candidate, &setup.info, nullptr, &device->handle) != VK_SUCCESS) continue;
        if (!device->api.load(device->handle, loader.DeviceProc, false)) { DestroyDevice(device->handle, nullptr); continue; }
        device->physical = candidate; device->family = family; device->properties = properties;
        device->lsfgCapable = true; device->lsfgNullDescriptor = setup.nullDescriptor;
        device->timestampBits = families[family].timestampValidBits;
        GetPhysicalDeviceMemoryProperties(candidate, &device->memory);
        frame.device = std::move(device);
#define DEVICE(slot, name) slot = reinterpret_cast<PFN_vk##name>(loader.DeviceProc(frame.device->handle, "vk" #name)); if (!slot) return false;
        DEVICE(BufferProperties, GetAndroidHardwareBufferPropertiesANDROID)
        DEVICE(ImportFd, ImportSemaphoreFdKHR) DEVICE(ExportFd, GetSemaphoreFdKHR)
        auto getQueue = reinterpret_cast<PFN_vkGetDeviceQueue>(loader.DeviceProc(frame.device->handle, "vkGetDeviceQueue"));
        if (!getQueue) return false;
        getQueue(frame.device->handle, family, 0, &frame.queue);
#undef DEVICE
        frame.extent = frame.workExtent = extent; frame.format = VK_FORMAT_R8G8B8A8_UNORM;
        bufferUsage = hardwareUsage.androidHardwareBufferUsage | AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE | AHARDWAREBUFFER_USAGE_GPU_COLOR_OUTPUT;
        frame.multiplier = settings().multiplier;
        RTX_INFO("[LSFG.EGL] compute device ready: realGPU=%s queueFamily=%u AHB+SYNC_FD supported", properties.deviceName, family);
        return frame.queue != VK_NULL_HANDLE;
    }
    RTX_WARN("[LSFG.EGL] no compatible Vulkan device for AHB/SYNC_FD and LSFG shaders");
    return false;
}
bool Gpu::importImage(SharedImage &image, VkImageUsageFlags usage) {
    auto &d = *frame.device; auto &a = d.api;
    VkAndroidHardwareBufferFormatPropertiesANDROID format{VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_FORMAT_PROPERTIES_ANDROID};
    VkAndroidHardwareBufferPropertiesANDROID props{VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_PROPERTIES_ANDROID, &format};
    if (BufferProperties(d.handle, image.buffer, &props) != VK_SUCCESS || format.format != VK_FORMAT_R8G8B8A8_UNORM) return false;
    uint64_t limit = uint64_t(settings().lsfg.memoryMiB) << 20;
    if (frame.imageMemoryBytes > limit || props.allocationSize > limit - frame.imageMemoryBytes) return false;
    VkExternalMemoryImageCreateInfo external{VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO};
    external.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_ANDROID_HARDWARE_BUFFER_BIT_ANDROID;
    VkImageCreateInfo create{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, &external};
    create.imageType = VK_IMAGE_TYPE_2D; create.format = format.format;
    create.extent = {frame.extent.width, frame.extent.height, 1}; create.mipLevels = create.arrayLayers = 1;
    create.samples = VK_SAMPLE_COUNT_1_BIT; create.tiling = VK_IMAGE_TILING_OPTIMAL;
    create.usage = usage | VK_IMAGE_USAGE_SAMPLED_BIT; create.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (a.CreateImage(d.handle, &create, nullptr, &image.vk.handle) != VK_SUCCESS) return false;
    uint32_t type = 0;
    while (type < d.memory.memoryTypeCount && !(props.memoryTypeBits & (1u << type))) ++type;
    if (type == d.memory.memoryTypeCount) return false;
    VkMemoryDedicatedAllocateInfo dedicated{VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO}; dedicated.image = image.vk.handle;
    VkImportAndroidHardwareBufferInfoANDROID imported{VK_STRUCTURE_TYPE_IMPORT_ANDROID_HARDWARE_BUFFER_INFO_ANDROID, &dedicated}; imported.buffer = image.buffer;
    VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &imported};
    allocation.allocationSize = props.allocationSize; allocation.memoryTypeIndex = type;
    if (a.AllocateMemory(d.handle, &allocation, nullptr, &image.vk.memory) != VK_SUCCESS) return false;
    frame.imageMemoryBytes += props.allocationSize;
    if (a.BindImageMemory(d.handle, image.vk.handle, image.vk.memory, 0) != VK_SUCCESS) return false;
    image.vk.layout = VK_IMAGE_LAYOUT_GENERAL;
    return true;
}
bool Gpu::initialize() {
    auto &d = *frame.device; auto &a = d.api;
    for (auto &image : frame.frames)
        if (!fg::allocateImage(frame, image, "egl_history", frame.extent, frame.format, VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT)) return false;
    if (!fg::allocateImage(frame, frame.generated, "egl_generated", frame.extent, frame.format, VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT)) return false;
    if (!initializeRuntime(frame)) return false;
    VkCommandPoolCreateInfo pool{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO}; pool.queueFamilyIndex = d.family;
    if (a.CreateCommandPool(d.handle, &pool, nullptr, &frame.commandPool) != VK_SUCCESS) return false;
    commands.resize(frame.multiplier);
    VkCommandBufferAllocateInfo cb{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    cb.commandPool = frame.commandPool; cb.commandBufferCount = uint32_t(commands.size()); cb.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    if (a.AllocateCommandBuffers(d.handle, &cb, commands.data()) != VK_SUCCESS) return false;
    VkFenceCreateInfo fence{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO}; fence.flags = VK_FENCE_CREATE_SIGNALED_BIT;
    if (a.CreateFence(d.handle, &fence, nullptr, &frame.fence) != VK_SUCCESS) return false;
    VkSemaphoreCreateInfo semaphore{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    if (a.CreateSemaphore(d.handle, &semaphore, nullptr, &capture) != VK_SUCCESS) return false;
    readWaits.resize(frame.multiplier - 1); outputs.resize(frame.multiplier - 1);
    for (auto &wait : readWaits) if (a.CreateSemaphore(d.handle, &semaphore, nullptr, &wait) != VK_SUCCESS) return false;
    VkExportSemaphoreCreateInfo exportInfo{VK_STRUCTURE_TYPE_EXPORT_SEMAPHORE_CREATE_INFO}; exportInfo.handleTypes = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT;
    semaphore.pNext = &exportInfo;
    for (auto &output : outputs) if (a.CreateSemaphore(d.handle, &semaphore, nullptr, &output) != VK_SUCCESS) return false;
    frame.initialized = true;
    return true;
}
bool Gpu::complete() { return frame.device->api.WaitForFences(frame.device->handle, 1, &frame.fence, VK_TRUE, 0) == VK_SUCCESS; }
void Gpu::releaseImage(SharedImage &image) {
    if (!frame.device) return;
    auto &a = frame.device->api; auto d = frame.device->handle;
    if (image.vk.view) a.DestroyImageView(d, image.vk.view, nullptr);
    if (image.vk.handle) a.DestroyImage(d, image.vk.handle, nullptr);
    if (image.vk.memory) a.FreeMemory(d, image.vk.memory, nullptr);
    image.vk = {};
}
void Gpu::finish() { if (frame.device) frame.device->api.DeviceWaitIdle(frame.device->handle); }
void Gpu::destroy() {
    if (frame.device) {
        finish();
        auto &a = frame.device->api; auto d = frame.device->handle;
        fg::release(frame);
        if (capture) a.DestroySemaphore(d, capture, nullptr);
        for (auto value : readWaits) if (value) a.DestroySemaphore(d, value, nullptr);
        for (auto value : outputs) if (value) a.DestroySemaphore(d, value, nullptr);
        DestroyDevice(d, nullptr);
        frame.device.reset();
        capture = VK_NULL_HANDLE; readWaits.clear(); outputs.clear(); commands.clear();
    }
    if (instance && DestroyInstance) DestroyInstance(instance, nullptr);
    instance = VK_NULL_HANDLE;
}
Gpu::~Gpu() { destroy(); }
}
