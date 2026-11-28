#pragma once

// Shared EGL/Vulkan resolvers must be hooked once, including when GPU spoofing is off.
void installVirtualGraphicsResolvers();
void* virtualScreenProc(const char* name, void* resolved);
void installVirtualPresentationHooks();
