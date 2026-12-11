#include "screen.h"
#include "../settings.h"
#include "../log.h"
#include "../elf_symbols.h"
#include "../fps_limiter.h"
#include "../engine_host.h"
#include "../overrides/config.h"
#include "../overrides/java_hooks.h"
#include "screen_hooks_dex.h"
#include <dobby.h>
#include <lsplant.hpp>
#include <cstring>

namespace rtx::screen {
namespace {
ElfSymbols art;
jobject retainedLoader = nullptr;
bool checked(JNIEnv *env, bool valid, const char *stage) {
    if (valid && !env->ExceptionCheck()) return true;
    if (env->ExceptionCheck()) { env->ExceptionDescribe(); env->ExceptionClear(); }
    RTX_WARN("[Screen] Java setup failed: %s", stage);
    return false;
}
int findArt(dl_phdr_info *info, size_t, void *) {
    if (!info->dlpi_name) return 0;
    const char *name = std::strrchr(info->dlpi_name, '/');
    name = name ? name + 1 : info->dlpi_name;
    return !std::strcmp(name, "libart.so") && art.load(info->dlpi_name, info->dlpi_addr) ? 1 : 0;
}
void *inlineHook(void *target, void *replacement) {
    dobby_dummy_func_t backup = nullptr;
    if (DobbyHook(target, reinterpret_cast<dobby_dummy_func_t>(replacement), &backup) != 0) {
        RTX_WARN("[Screen] ART inline hook rejected target=%p", target);
        return nullptr;
    }
    return reinterpret_cast<void *>(backup);
}
jobject hook(JNIEnv *env, jclass, jobject target, jobject owner, jobject callback) {
    return lsplant::Hook(env, target, owner, callback);
}
jboolean deoptimize(JNIEnv *env, jclass, jobject method) { return lsplant::Deoptimize(env, method); }
void reportDisplay(JNIEnv *, jclass, jint width, jint height, jfloat maxRefreshRate) { host::reportDisplay(width, height, maxRefreshRate); }
bool trustPayload(JNIEnv *env, jobject loader) {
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
bool setup(JNIEnv *env) {
    if (!checked(env, dl_iterate_phdr(findArt, nullptr) == 1, "loaded ART symbols")) return false;
    lsplant::InitInfo init;
    init.inline_hooker = inlineHook;
    init.inline_unhooker = [](void *target) { return DobbyDestroy(target) == 0; };
    init.art_symbol_resolver = [](std::string_view name) { return art.find(name); };
    init.art_symbol_prefix_resolver = [](std::string_view name) { return art.find(name, true); };
    init.generated_class_name = "NullGameTurboScreen_";
    if (!checked(env, lsplant::Init(env, init), "LSPlant initialization")) return false;
    jclass classLoader = env->FindClass("java/lang/ClassLoader");
    if (!checked(env, classLoader, "ClassLoader")) return false;
    jmethodID system = env->GetStaticMethodID(classLoader, "getSystemClassLoader", "()Ljava/lang/ClassLoader;");
    if (!checked(env, system, "system loader method")) return false;
    jobject parent = env->CallStaticObjectMethod(classLoader, system);
    if (!checked(env, parent, "system loader")) return false;
    jobject buffer = env->NewDirectByteBuffer(const_cast<unsigned char *>(kScreenHookDex), kScreenHookDexSize);
    if (!checked(env, buffer, "embedded DEX buffer")) return false;
    jclass memory = env->FindClass("dalvik/system/InMemoryDexClassLoader");
    if (!checked(env, memory, "in-memory loader class")) return false;
    jmethodID ctor = env->GetMethodID(memory, "<init>", "(Ljava/nio/ByteBuffer;Ljava/lang/ClassLoader;)V");
    if (!checked(env, ctor, "in-memory loader constructor")) return false;
    jobject loader = env->NewObject(memory, ctor, buffer, parent);
    if (!checked(env, loader, "embedded DEX loader") || !trustPayload(env, loader)) return false;
    retainedLoader = env->NewGlobalRef(loader);
    if (!checked(env, retainedLoader, "retained loader")) return false;
    jmethodID load = env->GetMethodID(classLoader, "loadClass", "(Ljava/lang/String;)Ljava/lang/Class;");
    if (!checked(env, load, "loadClass")) return false;
    jstring name = env->NewStringUTF("com.yassernull.nullgameturbo.screen.ScreenHooks");
    if (!checked(env, name, "helper class name")) return false;
    auto helper = static_cast<jclass>(env->CallObjectMethod(loader, load, name));
    if (!checked(env, helper, "screen helper class")) return false;
    JNINativeMethod natives[] = {
        {const_cast<char *>("hook"), const_cast<char *>("(Ljava/lang/reflect/Method;Ljava/lang/Object;Ljava/lang/reflect/Method;)Ljava/lang/reflect/Method;"), reinterpret_cast<void *>(hook)},
        {const_cast<char *>("deoptimize"), const_cast<char *>("(Ljava/lang/reflect/Method;)Z"), reinterpret_cast<void *>(deoptimize)}
    };
    int overrideCount = overrides::installJavaHooks(env, loader, load, natives);
    if (!settings().screen.fields && !frameIntervalNs() && !host::wantsDisplayInfo()) return overrideCount > 0;
    JNINativeMethod display[] = {
        {const_cast<char *>("reportDisplay"), const_cast<char *>("(IIF)V"), reinterpret_cast<void *>(reportDisplay)}
    };
    if (!checked(env, env->RegisterNatives(helper, natives, 2) == JNI_OK && env->RegisterNatives(helper, display, 1) == JNI_OK, "screen native bridge")) return false;
    jmethodID install = env->GetStaticMethodID(helper, "install", "(IIFI[I[I[FJ)I");
    if (!checked(env, install, "screen installer")) return false;
    const auto &s = settings().screen;
    unsigned count = (s.fields & Modes) ? s.modeCount : 0;
    jintArray widths = env->NewIntArray(count), heights = env->NewIntArray(count);
    jfloatArray rates = env->NewFloatArray(count);
    if (!checked(env, widths && heights && rates, "screen mode arrays")) return false;
    jint w[maxModes]{}, h[maxModes]{}; jfloat fps[maxModes]{};
    for (unsigned i = 0; i < count; ++i) { w[i] = s.modes[i].width; h[i] = s.modes[i].height; fps[i] = s.modes[i].fps; }
    env->SetIntArrayRegion(widths, 0, count, w);
    env->SetIntArrayRegion(heights, 0, count, h);
    env->SetFloatArrayRegion(rates, 0, count, fps);
    if (!checked(env, true, "populate screen modes")) return false;
    jint active = env->CallStaticIntMethod(helper, install, (s.fields & Resolution) ? s.width : 0,
        (s.fields & Resolution) ? s.height : 0, (s.fields & Fps) ? s.fps : 0.0f,
        (s.fields & Dpi) ? s.dpi : 0, widths, heights, rates, static_cast<jlong>(frameIntervalNs()));
    return checked(env, active > 0 || overrideCount > 0, "screen Java hooks");
}
}
bool installJavaHooks(JNIEnv *env) {
    if (!settings().screen.fields && !frameIntervalNs() && overrides::config().empty() && !host::wantsDisplayInfo()) return false;
    if (!checked(env, env->PushLocalFrame(192) == JNI_OK, "screen local frame")) return false;
    bool result = setup(env);
    env->PopLocalFrame(nullptr);
    return result;
}
}
