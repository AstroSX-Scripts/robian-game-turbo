#pragma once

// "Disable all hooks" in Settings: while set, every DobbyHook in this
// library installs nothing (see Dobby/dobby.h), so a guest runs on the
// system's own libc, EGL, GLES and Vulkan.
void setVirtualHooksDisabled(bool disabled);
bool virtualHooksDisabled();
