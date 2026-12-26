#pragma once

// Settings > Logs & debug: native hooks and Java hooks can be turned off
// apart, to find which kind a crash comes from. While native hooks are off,
// every DobbyHook in this library installs nothing (see Dobby/dobby.h), so a
// guest runs on the system's own libc, EGL, GLES and Vulkan. While Java hooks
// are off, the Java natives JniHook would replace keep their own code.
void setVirtualHookGates(bool nativeHooksOff, bool javaHooksOff);
bool virtualNativeHooksDisabled();
bool virtualJavaHooksDisabled();
