#include "resolution.h"
#include "elf_symbols.h"
#include "surface_hook_dex.h"
#include <android/log.h>
#include <dobby.h>
#include <lsplant.hpp>

namespace {
constexpr const char *kTag = "RTX_SPOOF_ZN";
ElfSymbols artSymbols;
jobject callbackRef = nullptr;
jobject loaderRef = nullptr;

bool checked(JNIEnv *env, bool valid, const char *stage) {
    bool exception = env->ExceptionCheck();
    if (valid && !exception) return true;
    if (exception) { env->ExceptionDescribe(); env->ExceptionClear(); }
    __android_log_print(ANDROID_LOG_ERROR, kTag, "[SurfaceView] Hook setup failed: %s", stage);
    return false;
}

int findArt(dl_phdr_info *info, size_t, void *) {
    const char *path = info->dlpi_name;
    if (!path) return 0;
    const char *name = strrchr(path, '/');
    name = name ? name + 1 : path;
    if (strcmp(name, "libart.so")) return 0;
    return artSymbols.load(path, info->dlpi_addr) ? 1 : 0;
}

void *artHook(void *target, void *replacement) {
    dobby_dummy_func_t backup = nullptr;
    if (DobbyHook(target, reinterpret_cast<dobby_dummy_func_t>(replacement), &backup) != 0) {
        __android_log_print(ANDROID_LOG_ERROR, kTag, "[SurfaceView] ART hook rejected at %p", target);
        return nullptr;
    }
    return reinterpret_cast<void *>(backup);
}

bool setup(JNIEnv *env) {
    if (dl_iterate_phdr(findArt, nullptr) != 1) {
        __android_log_print(ANDROID_LOG_ERROR, kTag, "[SurfaceView] Cannot resolve the loaded libart.so");
        return false;
    }
    lsplant::InitInfo init;
    init.inline_hooker = artHook;
    init.inline_unhooker = [](void *target) { return DobbyDestroy(target) == 0; };
    init.art_symbol_resolver = [](std::string_view name) { return artSymbols.find(name); };
    init.art_symbol_prefix_resolver = [](std::string_view name) { return artSymbols.find(name, true); };
    init.generated_class_name = "RtxSurfaceHook_";
    if (!checked(env, lsplant::Init(env, init), "LSPlant initialization")) return false;

    jclass classLoader = env->FindClass("java/lang/ClassLoader");
    if (!checked(env, classLoader, "ClassLoader class")) return false;
    jmethodID getSystem = env->GetStaticMethodID(classLoader, "getSystemClassLoader", "()Ljava/lang/ClassLoader;");
    if (!checked(env, getSystem, "system classloader method")) return false;
    jobject parent = env->CallStaticObjectMethod(classLoader, getSystem);
    if (!checked(env, parent, "system classloader")) return false;
    jobject buffer = env->NewDirectByteBuffer(const_cast<unsigned char *>(kSurfaceHookDex), kSurfaceHookDexSize);
    if (!checked(env, buffer, "embedded DEX buffer")) return false;
    jclass inMemory = env->FindClass("dalvik/system/InMemoryDexClassLoader");
    if (!checked(env, inMemory, "InMemoryDexClassLoader class")) return false;
    jmethodID loaderCtor = env->GetMethodID(inMemory, "<init>", "(Ljava/nio/ByteBuffer;Ljava/lang/ClassLoader;)V");
    if (!checked(env, loaderCtor, "DEX classloader constructor")) return false;
    jobject loader = env->NewObject(inMemory, loaderCtor, buffer, parent);
    if (!checked(env, loader, "DEX classloader")) return false;
    jmethodID loadClass = env->GetMethodID(classLoader, "loadClass", "(Ljava/lang/String;)Ljava/lang/Class;");
    if (!checked(env, loadClass, "loadClass method")) return false;
    jstring helperName = env->NewStringUTF("io.github.rtxzygisk.SurfaceResolutionHook");
    if (!checked(env, helperName, "callback class name")) return false;
    auto helper = static_cast<jclass>(env->CallObjectMethod(loader, loadClass, helperName));
    if (!checked(env, helper, "SurfaceResolutionHook class")) return false;
    jmethodID helperCtor = env->GetMethodID(helper, "<init>", "()V");
    if (!checked(env, helperCtor, "callback constructor")) return false;
    jobject callback = env->NewObject(helper, helperCtor);
    if (!checked(env, callback, "callback instance")) return false;
    jmethodID callbackId = env->GetMethodID(helper, "callback", "([Ljava/lang/Object;)Ljava/lang/Object;");
    if (!checked(env, callbackId, "callback method")) return false;
    jobject callbackMethod = env->ToReflectedMethod(helper, callbackId, JNI_FALSE);
    if (!checked(env, callbackMethod, "reflected callback")) return false;
    jmethodID bindBackup = env->GetMethodID(helper, "bindBackup", "(Ljava/lang/reflect/Method;)V");
    if (!checked(env, bindBackup, "backup binding method")) return false;
    jclass surfaceView = env->FindClass("android/view/SurfaceView");
    if (!checked(env, surfaceView, "SurfaceView class")) return false;
    jmethodID update = env->GetMethodID(surfaceView, "updateSurface", "()V");
    if (!checked(env, update, "SurfaceView.updateSurface()")) return false;
    jobject target = env->ToReflectedMethod(surfaceView, update, JNI_FALSE);
    if (!checked(env, target, "reflected SurfaceView.updateSurface")) return false;
    // Retain the loader/callback before installing a Java callback into ART.
    loaderRef = env->NewGlobalRef(loader);
    if (!checked(env, loaderRef, "global DEX loader reference")) return false;
    callbackRef = env->NewGlobalRef(callback);
    if (!checked(env, callbackRef, "global callback reference")) return false;
    jobject backup = lsplant::Hook(env, target, callback, callbackMethod);
    if (!checked(env, backup, "hook SurfaceView.updateSurface")) return false;
    env->CallVoidMethod(callback, bindBackup, backup);
    if (!checked(env, true, "bind original updateSurface")) {
        (void)lsplant::UnHook(env, target);
        return false;
    }
    __android_log_print(ANDROID_LOG_INFO, kTag,
        "[SurfaceView] Java hook installed: updateSurface -> buffer 100x100");
    return true;
}
} // namespace

bool installSurfaceViewHook(JNIEnv *env) {
    if (env->PushLocalFrame(64) != JNI_OK) {
        checked(env, false, "JNI local frame");
        return false;
    }
    bool result = setup(env);
    env->PopLocalFrame(nullptr);
    return result;
}
