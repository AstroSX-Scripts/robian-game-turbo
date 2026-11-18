#pragma once
#include <jni.h>
namespace zygisk { struct Api; }
namespace rtx::screen {
void registerRenderResolutionHooks();
bool installJavaHooks(JNIEnv *env);
bool installNativeSurfaceHooks(zygisk::Api *api, JNIEnv *env);
}
