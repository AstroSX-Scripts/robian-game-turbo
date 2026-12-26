#pragma once
#include <vulkan/vulkan_core.h>

// Texture quality for virtual apps (VIRTUAL_LOD_BIAS, VIRTUAL_TEXTURE_FILTERING,
// VIRTUAL_ANISOTROPY): applied to the game's own mipmapped textures and
// samplers as it sets them up, so the values are read once, at launch.
namespace virtual_texture {
// The game's vkCreateDevice: also enables samplerAnisotropy when a forced
// anisotropy needs it and the game left it off, and records the device's limits.
VkResult createDevice(PFN_vkCreateDevice original, VkPhysicalDevice physical, const VkDeviceCreateInfo* info,
                      const VkAllocationCallbacks* allocator, VkDevice* out);
void deviceDestroyed(VkDevice device);
// Our replacement for a GL or Vulkan entry point resolved by name, else nullptr.
void* route(const char* name, void* resolved);
}  // namespace virtual_texture
