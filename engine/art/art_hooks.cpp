// LSPlant set up on the loaded ART, with Dobby as its inline hooker.
#include "art_hooks.h"
#include "elf_symbols.h"
#include "../device/overrides.h"
#include "../engine.h"
#include "../hook.h"
#include <android/log.h>
#include <dobby.h>
#include <link.h>
#include <lsplant.hpp>
#include <cstring>
#include <string>
#include <mutex>

namespace robian::art {
namespace {
constexpr const char* kTag = "RobianJavaHooks";
ElfSymbols art;

int findArt(dl_phdr_info* info, size_t, void*) {
    if (!info->dlpi_name) return 0;
    const char* name = std::strrchr(info->dlpi_name, '/');
    name = name ? name + 1 : info->dlpi_name;
    return !std::strcmp(name, "libart.so") && art.load(info->dlpi_name, info->dlpi_addr) ? 1 : 0;
}
bool loadArt() {
    static const bool loaded = dl_iterate_phdr(findArt, nullptr) == 1;
    if (!loaded) __android_log_print(ANDROID_LOG_WARN, kTag, "ART symbols not found; no Java hooks");
    return loaded;
}
void* inlineHook(void* target, void* replacement) {
    void* backup = nullptr;
    if (engine::hookFunction(target, replacement, &backup, "art") != 0) {
        __android_log_print(ANDROID_LOG_WARN, kTag, "ART inline hook rejected target=%p", target);
        return nullptr;
    }
    return backup;
}
jobject hook(JNIEnv* env, jclass, jobject target, jobject owner, jobject callback) {
    return lsplant::Hook(env, target, owner, callback);
}
jboolean deoptimize(JNIEnv* env, jclass, jobject method) { return lsplant::Deoptimize(env, method); }
void reportDisplay(JNIEnv*, jclass, jint width, jint height, jfloat maxRefreshRate) {
    engine::setWindowSize(width, height);
    engine::setDisplayMaxRefreshRate(maxRefreshRate);
}
void touchScale(JNIEnv* env, jclass, jfloatArray out) {
    float scale[2];
    engine::touchScale(scale);
    env->SetFloatArrayRegion(out, 0, 2, scale);
}
void nativeActivity(JNIEnv*, jclass, jboolean value) { engine::setNativeActivity(value); }
void displayDensity(JNIEnv*, jclass, jint dpi, jboolean follows) { engine::setDisplayDensity(dpi, follows); }
jboolean mapsWindowTouches(JNIEnv*, jclass) { return engine::mapsWindowTouches() ? JNI_TRUE : JNI_FALSE; }
jboolean lowLatency(JNIEnv*, jclass) { return engine::lowLatencyWanted() ? JNI_TRUE : JNI_FALSE; }
jint touchSensitivity(JNIEnv*, jclass) { return engine::touchSensitivityWanted(); }
jlong frameInterval(JNIEnv*, jclass) { return engine::gameFrameInterval(); }
jboolean setStaticString(JNIEnv* env, jclass, jclass type, jstring name, jstring value) {
    const char* fieldName = env->GetStringUTFChars(name, nullptr);
    if (!fieldName) return false;
    jfieldID field = env->GetStaticFieldID(type, fieldName, "Ljava/lang/String;");
    env->ReleaseStringUTFChars(name, fieldName);
    if (!field || env->ExceptionCheck()) {
        env->ExceptionClear();
        return false;
    }
    env->SetStaticObjectField(type, field, value);
    if (env->ExceptionCheck()) {
        env->ExceptionClear();
        return false;
    }
    return true;
}
constexpr int kHookNativeCount = 2;
const JNINativeMethod kHooks[] = {
    {"hook", "(Ljava/lang/reflect/Method;Ljava/lang/Object;Ljava/lang/reflect/Method;)Ljava/lang/reflect/Method;",
     reinterpret_cast<void*>(hook)},
    {"deoptimize", "(Ljava/lang/reflect/Method;)Z", reinterpret_cast<void*>(deoptimize)}};
const JNINativeMethod kScreen[] = {{"reportDisplay", "(IIF)V", reinterpret_cast<void*>(reportDisplay)},
                                   {"nativeActivity", "(Z)V", reinterpret_cast<void*>(nativeActivity)},
                                   {"displayDensity", "(IZ)V", reinterpret_cast<void*>(displayDensity)},
                                   {"mapsWindowTouches", "()Z", reinterpret_cast<void*>(mapsWindowTouches)},
                                   {"touchScale", "([F)V", reinterpret_cast<void*>(touchScale)},
                                   {"lowLatency", "()Z", reinterpret_cast<void*>(lowLatency)},
                                   {"frameInterval", "()J", reinterpret_cast<void*>(frameInterval)},
                                   {"touchSensitivity", "()I", reinterpret_cast<void*>(touchSensitivity)}};
}  // namespace

bool allowHiddenApi(JNIEnv* env) {
    if (android_get_device_api_level() < 28) return true;
    if (!loadArt()) return false;
    using SetExemptions = void (*)(JNIEnv*, jclass, jobjectArray);
    // By prefix: newer builds of ART add a suffix to the names of static functions.
    const auto set = reinterpret_cast<SetExemptions>(
        art.find("_ZN3artL32VMRuntime_setHiddenApiExemptionsEP7_JNIEnvP7_jclassP13_jobjectArray", true));
    if (!set) {
        __android_log_print(ANDROID_LOG_WARN, kTag, "Hidden API exemptions not found; Java hooks may not start");
        return false;
    }
    // What LSPlant and the hooks look up is in these packages.
    constexpr const char* kPackages[] = {"Landroid/", "Ldalvik/"};
    if (env->PushLocalFrame(4) != JNI_OK) {
        env->ExceptionClear();
        return false;
    }
    jclass string = env->FindClass("java/lang/String");
    jobjectArray packages = string ? env->NewObjectArray(2, string, nullptr) : nullptr;
    for (jsize i = 0; packages && i < 2; ++i) env->SetObjectArrayElement(packages, i, env->NewStringUTF(kPackages[i]));
    const bool ready = packages && !env->ExceptionCheck();
    if (ready) set(env, nullptr, packages);
    const bool failed = !ready || env->ExceptionCheck();
    if (env->ExceptionCheck()) env->ExceptionClear();
    env->PopLocalFrame(nullptr);
    return !failed;
}

bool init(JNIEnv* env) {
    static std::once_flag once;
    static bool ready = false;
    std::call_once(once, [env] {
        if (!loadArt()) return;
        lsplant::InitInfo info;
        info.inline_hooker = inlineHook;
        info.inline_unhooker = [](void* target) { return DobbyDestroy(target) == 0; };
        info.art_symbol_resolver = [](std::string_view name) { return art.find(name); };
        info.art_symbol_prefix_resolver = [](std::string_view name) { return art.find(name, true); };
        info.generated_class_name = "RobianJavaHooks_";
        ready = lsplant::Init(env, info);
        if (env->ExceptionCheck()) {
            env->ExceptionDescribe();
            env->ExceptionClear();
            ready = false;
        }
        if (!ready) __android_log_print(ANDROID_LOG_WARN, kTag, "LSPlant could not start; no Java hooks");
    });
    return ready;
}

bool registerScreenNatives(JNIEnv* env, jclass screenHooks) {
    const bool registered = env->RegisterNatives(screenHooks, kHooks, kHookNativeCount) == JNI_OK &&
                            env->RegisterNatives(screenHooks, kScreen, sizeof(kScreen) / sizeof(kScreen[0])) == JNI_OK;
    if (env->ExceptionCheck()) {
        env->ExceptionDescribe();
        env->ExceptionClear();
        return false;
    }
    return registered;
}
int installOverrides(JNIEnv* env, jclass overrideHooks) {
    if (device::config().empty()) return 0;
    if (env->PushLocalFrame(32) != JNI_OK) {
        env->ExceptionClear();
        return 0;
    }
    static const JNINativeMethod kFields[] = {{"setStaticString",
                                               "(Ljava/lang/Class;Ljava/lang/String;Ljava/lang/String;)Z",
                                               reinterpret_cast<void*>(setStaticString)}};
    int hooked = 0;
    jmethodID install = nullptr;
    jbyteArray bytes = nullptr;
    const std::string payload = device::encode(device::config());
    if (env->RegisterNatives(overrideHooks, kHooks, kHookNativeCount) == JNI_OK &&
        env->RegisterNatives(overrideHooks, kFields, 1) == JNI_OK &&
        (install = env->GetStaticMethodID(overrideHooks, "install", "([B)I")) &&
        (bytes = env->NewByteArray(jsize(payload.size())))) {
        env->SetByteArrayRegion(bytes, 0, jsize(payload.size()), reinterpret_cast<const jbyte*>(payload.data()));
        if (!env->ExceptionCheck()) hooked = env->CallStaticIntMethod(overrideHooks, install, bytes);
    }
    if (env->ExceptionCheck()) {
        env->ExceptionDescribe();
        env->ExceptionClear();
        __android_log_print(ANDROID_LOG_WARN, kTag, "Java overrides not installed; the native ones still apply");
        hooked = 0;
    }
    env->PopLocalFrame(nullptr);
    return hooked;
}
}  // namespace robian::art
