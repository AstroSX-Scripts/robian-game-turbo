#pragma once
#include <jni.h>
#include <string>

// What a game is told about the device: system properties, Android settings,
// its RAM and /proc/cpuinfo, from the overrides of its profile (overrides.h). The same
// in every environment; each host only decides where the profile comes from.
namespace robian::device {
// Reads the overrides of a profile text, unless the host has set them already
// (setConfig). Once.
void configure(const std::string& profile);
// Hooks libc's property reads for the prop> overrides. Once.
void hookProperties();
// Sets android.os.Build's fields from the prop> overrides; returns how many.
// Plain JNI: works where Java cannot be hooked.
int applyBuildFields(JNIEnv* env);
// cpuinfo text in the kernel's layout, or empty when its processor records are unusable.
std::string normalizedCpuInfo(const std::string& text);
// Serves |content|, normalized, for /proc/cpuinfo through libc's open calls. Once.
void serveCpuInfo(const std::string& content);
// Serves the ram> overrides to the native side: /proc/meminfo, sysinfo and
// sysconf. Once.
void serveMemory();
}  // namespace robian::device
