#include "screen.h"
#include "../settings.h"
#include "../log.h"
#include "../fps_limiter.h"
#include "../engine_host.h"
#include "engine/device/overrides.h"
#include "screen_hooks_dex.h"
#include "engine/art/art_hooks.h"
#include <lsplant.hpp>
#include <cstring>
#include <string>

namespace game_module::screen {
namespace {
jobject retainedLoader = nullptr;
bool checked(JNIEnv* env, bool valid, const char* stage) {
    if (valid && !env->ExceptionCheck()) return true;
    if (env->ExceptionCheck()) {
        env->ExceptionDescribe();
        env->ExceptionClear();
    }
    MODULE_WARN("[Screen] Java setup failed: %s", stage);
    return false;
}
bool trustPayload(JNIEnv* env, jobject loader) {
    jclass base = env->FindClass("dalvik/system/BaseDexClassLoader");
    if (!checked(env, base, "BaseDexClassLoader")) return false;
    jfieldID pathId = env->GetFieldID(base, "pathList", "Ldalvik/system/DexPathList;");
    if (!checked(env, pathId, "DEX path list field")) return false;
    jobject path = env->GetObjectField(loader, pathId);
    if (!checked(env, path, "DEX path list")) return false;
    jclass pathClass = env->GetObjectClass(path);
    jfieldID elementsId = env->GetFieldID(pathClass, "dexElements", "[Ldalvik/system/DexPathList$Element;");
    if (!checked(env, elementsId, "DEX elements field")) return false;
    auto elements = static_cast<jobjectArray>(env->GetObjectField(path, elementsId));
    if (!checked(env, elements, "DEX elements")) return false;
    bool trusted = false;
    for (jsize i = 0; i < env->GetArrayLength(elements); ++i) {
        jobject element = env->GetObjectArrayElement(elements, i);
        jclass elementClass = element ? env->GetObjectClass(element) : nullptr;
        if (!checked(env, elementClass, "DEX element class")) return false;
        jfieldID dexId = env->GetFieldID(elementClass, "dexFile", "Ldalvik/system/DexFile;");
        if (!checked(env, dexId, "DEX file field")) return false;
        jobject dex = env->GetObjectField(element, dexId);
        if (!dex) continue;
        jclass dexClass = env->GetObjectClass(dex);
        jfieldID cookieId = env->GetFieldID(dexClass, "mCookie", "Ljava/lang/Object;");
        if (!checked(env, cookieId, "DEX cookie field")) return false;
        jobject cookie = env->GetObjectField(dex, cookieId);
        if (!checked(env, cookie, "DEX cookie")) return false;
        if (!checked(env, lsplant::MakeDexFileTrusted(env, cookie), "trust embedded DEX")) return false;
        trusted = true;
    }
    return checked(env, trusted, "embedded DEX trust");
}
jclass loadClass(JNIEnv* env, const char* name) {
    jclass classLoader = env->FindClass("java/lang/ClassLoader");
    if (!classLoader) return nullptr;
    jmethodID load = env->GetMethodID(classLoader, "loadClass", "(Ljava/lang/String;)Ljava/lang/Class;");
    jstring text = load ? env->NewStringUTF(name) : nullptr;
    return text ? static_cast<jclass>(env->CallObjectMethod(retainedLoader, load, text)) : nullptr;
}
// The shared Java layer and, from it, the picture the in-game menu asks for. Hooks nothing.
bool load(JNIEnv* env, const std::string& dataDir) {
    jclass classLoader = env->FindClass("java/lang/ClassLoader");
    if (!checked(env, classLoader, "ClassLoader")) return false;
    jmethodID system = env->GetStaticMethodID(classLoader, "getSystemClassLoader", "()Ljava/lang/ClassLoader;");
    if (!checked(env, system, "system loader method")) return false;
    jobject parent = env->CallStaticObjectMethod(classLoader, system);
    if (!checked(env, parent, "system loader")) return false;
    jobject buffer = env->NewDirectByteBuffer(const_cast<unsigned char*>(kScreenHookDex), kScreenHookDexSize);
    if (!checked(env, buffer, "embedded DEX buffer")) return false;
    jclass memory = env->FindClass("dalvik/system/InMemoryDexClassLoader");
    if (!checked(env, memory, "in-memory loader class")) return false;
    jmethodID ctor = env->GetMethodID(memory, "<init>", "(Ljava/nio/ByteBuffer;Ljava/lang/ClassLoader;)V");
    if (!checked(env, ctor, "in-memory loader constructor")) return false;
    jobject loader = env->NewObject(memory, ctor, buffer, parent);
    if (!checked(env, loader, "embedded DEX loader")) return false;
    retainedLoader = env->NewGlobalRef(loader);
    if (!checked(env, retainedLoader, "retained loader")) return false;
    if (dataDir.empty()) return true;
    jclass picture = loadClass(env, "com.yassernull.robiangameturbo.screen.GamePicture");
    if (!checked(env, picture, "picture class")) return true;
    jmethodID serve = env->GetStaticMethodID(picture, "serve", "(Ljava/lang/String;Ljava/lang/String;)V");
    if (!checked(env, serve, "picture requests")) return true;
    env->CallStaticVoidMethod(picture, serve, env->NewStringUTF(dataDir.c_str()), env->NewStringUTF(pictureName));
    checked(env, true, "picture requests started");
    return true;
}
bool setup(JNIEnv* env, bool touches) {
    if (!checked(env, robian::art::init(env), "LSPlant initialization")) return false;
    if (!trustPayload(env, retainedLoader)) return false;
    jclass helper = loadClass(env, "com.yassernull.robiangameturbo.screen.ScreenHooks");
    if (!checked(env, helper, "screen helper class")) return false;
    jclass overrides = loadClass(env, "com.yassernull.robiangameturbo.overrides.OverrideHooks");
    int overrideCount = checked(env, overrides, "overrides class") ? robian::art::installOverrides(env, overrides) : 0;
    if (!settings().screen.fields && !frameIntervalNs() && !host::wantsDisplayInfo()) return overrideCount > 0;
    if (!checked(env, robian::art::registerScreenNatives(env, helper), "screen native bridge")) return false;
    jmethodID setTouches = env->GetStaticMethodID(helper, "setTouches", "(Z)V");
    if (!checked(env, setTouches, "touch switch")) return false;
    env->CallStaticVoidMethod(helper, setTouches, touches ? JNI_TRUE : JNI_FALSE);
    jmethodID install = env->GetStaticMethodID(helper, "installFromProfile", "(Ljava/lang/String;)I");
    if (!checked(env, install, "screen installer")) return false;
    jstring profile = env->NewStringUTF(profileText().c_str());
    if (!checked(env, profile, "profile text")) return false;
    jint active = env->CallStaticIntMethod(helper, install, profile);
    return checked(env, active > 0 || overrideCount > 0, "screen Java hooks");
}
}  // namespace
bool installJavaHooks(JNIEnv* env, const std::string& dataDir, bool touches) {
    if (!checked(env, env->PushLocalFrame(192) == JNI_OK, "screen local frame")) return false;
    const bool hooks = settings().screen.fields || frameIntervalNs() || !robian::device::config().empty() ||
                       host::wantsDisplayInfo();
    const bool result = load(env, dataDir) && hooks && setup(env, touches);
    env->PopLocalFrame(nullptr);
    return result;
}
}  // namespace game_module::screen
