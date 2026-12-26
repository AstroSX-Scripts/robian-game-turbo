#pragma once
#include <jni.h>

// Java method hooks through LSPlant on the process's own ART, for the hosts
// with no other way to hook Java: the Magisk module and the patched game.
// Not part of engine/SOURCES.txt: the virtual environment hooks Java its own
// way and does not link LSPlant.
namespace robian::art {
// Lets an app's own classes use the hidden Android methods the hooks need; call before init. The
// Magisk module does not need it: its classes are trusted (MakeDexFileTrusted).
bool allowHiddenApi(JNIEnv* env);
// Prepares LSPlant once per process; false when ART cannot be hooked.
bool init(JNIEnv* env);
// Registers ScreenHooks' natives: "hook" and "deoptimize", "reportDisplay", which hands
// the real display to the engine, "nativeActivity", the kind of the game's
// activity, "displayDensity", "mapsWindowTouches", and "touchScale", "lowLatency" and
// "touchSensitivity", which JavaTouches reads.
bool registerScreenNatives(JNIEnv* env, jclass screenHooks);
// Gives OverrideHooks its natives and installs the Java side of the profile's
// overrides (engine/device): SystemProperties and Android settings. Returns
// how many methods it hooked; 0 when there is nothing to override.
int installOverrides(JNIEnv* env, jclass overrideHooks);
}  // namespace robian::art
