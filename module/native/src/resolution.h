#pragma once
#include <jni.h>
namespace zygisk { struct Api; }
bool installNativeSurfaceHooks(zygisk::Api *api, JNIEnv *env);
bool installSurfaceViewHook(JNIEnv *env);
namespace rtx { void registerResolutionHooks(); }
