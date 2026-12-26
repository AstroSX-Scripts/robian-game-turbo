#pragma once
#include <jni.h>

// Java method hooks through LSPlant on the process's own ART, for the hosts
// with no other way to hook Java: the Magisk module and the patched game.
// Not part of engine/SOURCES.txt: the virtual environment hooks Java its own
// way and does not link LSPlant.
namespace robian::art {
// Prepares LSPlant once per process; false when ART cannot be hooked.
bool init(JNIEnv* env);
// "hook" and "deoptimize", for a class that declares those two natives
// (ScreenHooks, OverrideHooks).
inline constexpr int kHookNativeCount = 2;
const JNINativeMethod* hookNatives();
// Registers ScreenHooks' natives: the two above, "reportDisplay", which hands
// the real display to the engine, and "touchScale" and "lowLatency", which
// JavaTouches reads.
bool registerScreenNatives(JNIEnv* env, jclass screenHooks);
}  // namespace robian::art
