#include "direct_dispatch.h"
#include "core/device.hpp"
#include "core/image.hpp"
#include "core/buffer.hpp"
#include "core/commandbuffer.hpp"
#include "common/exception.hpp"
#include "common/utils.hpp"
#include <algorithm>
#include <cstring>
#include <utility>

namespace {
void check(VkResult result, const char *stage) { if (result != VK_SUCCESS) throw LSFG::vulkan_error(result, stage); }
template<class T, class Delete> std::shared_ptr<T> own(T handle, Delete destroy) {
    return std::shared_ptr<T>(new T(handle), [destroy](T *value) { destroy(*value); delete value; });
}
uint32_t memoryType(uint32_t bits, VkMemoryPropertyFlags required) {
    const auto &memory = rtx::lsfg::dispatch().memory;
    for (uint32_t i = 0; i < memory.memoryTypeCount; ++i)
        if ((bits & (1u << i)) && (memory.memoryTypes[i].propertyFlags & required) == required) return i;
    throw std::runtime_error("LSFG memory type unavailable");
}
std::shared_ptr<VkDeviceMemory> allocate(VkDevice device, const VkMemoryRequirements &requirements, VkMemoryPropertyFlags flags) {
    auto budget = rtx::lsfg::dispatch().budget;
    if (budget->used > budget->limit || requirements.size > budget->limit - budget->used)
        throw std::runtime_error("LSFG memory budget exceeded");
    VkMemoryAllocateInfo info{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    info.allocationSize = requirements.size; info.memoryTypeIndex = memoryType(requirements.memoryTypeBits, flags);
    VkDeviceMemory memory = VK_NULL_HANDLE;
    check(vkAllocateMemory(device, &info, nullptr, &memory), "LSFG memory allocation");
    budget->used += requirements.size;
    auto free = rtx::lsfg::dispatch().api.FreeMemory;
    return own(memory, [device, free, budget, size = requirements.size](VkDeviceMemory value) {
        free(device, value, nullptr); budget->used -= size;
    });
}
}
namespace LSFG::Core {
Device::Device(VkDevice handle, VkPhysicalDevice physical, uint32_t family, bool nullDescriptor)
    : device(std::make_shared<VkDevice>(handle)), physicalDevice(physical), computeFamilyIdx(family), nullDescriptorSupported(nullDescriptor) {
    if (!nullDescriptor) fallbackDescriptorImage = std::make_shared<Image>(*this, VkExtent2D{1, 1}, VK_FORMAT_R8G8B8A8_UNORM,
        VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
}
const Image &Device::getFallbackDescriptorImage() const { return *fallbackDescriptorImage; }
Image::Image(VkImage handle, VkImageView imageView, VkExtent2D size, VkFormat imageFormat)
    : image(std::make_shared<VkImage>(handle)), memory(std::make_shared<VkDeviceMemory>(VK_NULL_HANDLE)),
      view(std::make_shared<VkImageView>(imageView)), layout(std::make_shared<VkImageLayout>(VK_IMAGE_LAYOUT_GENERAL)),
      extent(size), format(imageFormat), aspectFlags(VK_IMAGE_ASPECT_COLOR_BIT) {}
Image::Image(const Device &device, VkExtent2D size, VkFormat imageFormat, VkImageUsageFlags usage, VkImageAspectFlags aspect)
    : extent{std::max(1u, size.width), std::max(1u, size.height)}, format(imageFormat), aspectFlags(aspect) {
    auto dev = device.handle();
    VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    info.imageType = VK_IMAGE_TYPE_2D; info.format = format; info.extent = {extent.width, extent.height, 1};
    info.mipLevels = info.arrayLayers = 1; info.samples = VK_SAMPLE_COUNT_1_BIT;
    info.tiling = VK_IMAGE_TILING_OPTIMAL; info.usage = usage; info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    VkImage handle = VK_NULL_HANDLE;
    check(vkCreateImage(dev, &info, nullptr, &handle), "LSFG image creation");
    auto destroy = rtx::lsfg::dispatch().api.DestroyImage;
    image = own(handle, [dev, destroy](VkImage value) { destroy(dev, value, nullptr); });
    VkMemoryRequirements requirements{};
    vkGetImageMemoryRequirements(dev, handle, &requirements);
    memory = allocate(dev, requirements, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    check(vkBindImageMemory(dev, handle, *memory, 0), "LSFG image binding");
    VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vi.image = handle; vi.viewType = VK_IMAGE_VIEW_TYPE_2D; vi.format = format;
    vi.subresourceRange = {aspectFlags, 0, 1, 0, 1};
    VkImageView imageView = VK_NULL_HANDLE;
    check(vkCreateImageView(dev, &vi, nullptr, &imageView), "LSFG image view");
    auto destroyView = rtx::lsfg::dispatch().api.DestroyImageView;
    view = own(imageView, [dev, destroyView](VkImageView value) { destroyView(dev, value, nullptr); });
    layout = std::make_shared<VkImageLayout>(VK_IMAGE_LAYOUT_UNDEFINED);
}
Image::Image(const Device &device, VkExtent2D size, VkFormat format, VkImageUsageFlags usage, VkImageAspectFlags aspect, int fd)
    : Image(device, size, format, usage, aspect) {
    if (fd >= 0) throw std::runtime_error("direct LSFG does not import opaque memory FDs");
}
void Buffer::construct(const Device &device, const void *data, VkBufferUsageFlags usage) {
    auto dev = device.handle();
    VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO}; info.size = size; info.usage = usage;
    VkBuffer handle = VK_NULL_HANDLE;
    check(vkCreateBuffer(dev, &info, nullptr, &handle), "LSFG buffer creation");
    auto destroy = rtx::lsfg::dispatch().api.DestroyBuffer;
    buffer = own(handle, [dev, destroy](VkBuffer value) { destroy(dev, value, nullptr); });
    VkMemoryRequirements requirements{};
    vkGetBufferMemoryRequirements(dev, handle, &requirements);
    memory = allocate(dev, requirements, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    check(vkBindBufferMemory(dev, handle, *memory, 0), "LSFG buffer binding");
    update(device, data, uint32_t(size), 0);
}
void Buffer::update(const Device &device, const void *data, uint32_t length, uint32_t offset) {
    if (offset > size || length > size - offset) throw std::runtime_error("LSFG uniform update bounds");
    void *mapped = nullptr;
    check(vkMapMemory(device.handle(), *memory, 0, size, 0, &mapped), "LSFG uniform map");
    std::memcpy(static_cast<unsigned char *>(mapped) + offset, data, length);
    vkUnmapMemory(device.handle(), *memory);
}
CommandBuffer::CommandBuffer(VkCommandBuffer command)
    : state(std::make_shared<CommandBufferState>(CommandBufferState::Recording)), commandBuffer(std::make_shared<VkCommandBuffer>(command)) {}
void CommandBuffer::dispatch(uint32_t x, uint32_t y, uint32_t z) const { vkCmdDispatch(handle(), x, y, z); }
}
namespace LSFG::Utils {
BarrierBuilder &BarrierBuilder::addR2W(Core::Image &image) {
    VkImageMemoryBarrier2 barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
    barrier.oldLayout = image.getLayout(); barrier.newLayout = VK_IMAGE_LAYOUT_GENERAL;
    barrier.dstAccessMask = VK_ACCESS_2_SHADER_WRITE_BIT; barrier.image = image.handle();
    barrier.subresourceRange = {image.getAspectFlags(), 0, 1, 0, 1};
    barriers.push_back(barrier); image.setLayout(VK_IMAGE_LAYOUT_GENERAL); return *this;
}
BarrierBuilder &BarrierBuilder::addW2R(Core::Image &image) {
    addR2W(image); barriers.back().dstAccessMask = VK_ACCESS_2_SHADER_READ_BIT; return *this;
}
void BarrierBuilder::build() const {
    std::vector<VkImageMemoryBarrier> legacy;
    legacy.reserve(barriers.size());
    for (auto source : barriers) {
        VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        barrier.oldLayout = source.oldLayout; barrier.newLayout = source.newLayout;
        barrier.srcAccessMask = source.oldLayout == VK_IMAGE_LAYOUT_UNDEFINED ? 0 : VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
        barrier.dstAccessMask = VkAccessFlags(source.dstAccessMask);
        barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.image = source.image; barrier.subresourceRange = source.subresourceRange;
        legacy.push_back(barrier);
    }
    vkCmdPipelineBarrier(commandBuffer->handle(), VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
        0, 0, nullptr, 0, nullptr, uint32_t(legacy.size()), legacy.data());
}
}
