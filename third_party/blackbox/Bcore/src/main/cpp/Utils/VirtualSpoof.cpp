#include <sys/system_properties.h>
#include <jni.h>
#include <android/log.h>
#include <dlfcn.h>
#include <cstring>
#include <string>
#include <unordered_map>
#include "Dobby/dobby.h"

namespace {
// Immutable after guest configuration; the host and other guest processes keep real values.
std::unordered_map<std::string, std::string> properties;
bool configured = false;
int (*originalGet)(const char*, char*) = nullptr;
using PropertyCallback = void (*)(void*, const char*, const char*, uint32_t);
using PropertyReadCallback = void (*)(const prop_info*, PropertyCallback, void*);
PropertyReadCallback originalReadCallback = nullptr;

int propertyGet(const char* name, char* value) {
    auto found = name ? properties.find(name) : properties.end();
    if (found != properties.end()) {
        std::strncpy(value, found->second.c_str(), PROP_VALUE_MAX - 1);
        value[PROP_VALUE_MAX - 1] = '\0';
        return static_cast<int>(std::strlen(value));
    }
    return originalGet(name, value);
}

struct CallbackContext {
    PropertyCallback callback;
    void* cookie;
};
void propertyValue(void* cookie, const char* name, const char* value, uint32_t serial) {
    auto* context = static_cast<CallbackContext*>(cookie);
    auto found = name ? properties.find(name) : properties.end();
    context->callback(context->cookie, name,
                      found != properties.end() ? found->second.c_str() : value, serial);
}
void propertyReadCallback(const prop_info* info, PropertyCallback callback, void* cookie) {
    CallbackContext context{callback, cookie};
    originalReadCallback(info, propertyValue, &context);
}

void setBuildField(JNIEnv* env, jclass build, const char* field, const char* property) {
    auto found = properties.find(property);
    if (found == properties.end()) return;
    jfieldID id = env->GetStaticFieldID(build, field, "Ljava/lang/String;");
    if (!id) { env->ExceptionClear(); return; }
    jstring value = env->NewStringUTF(found->second.c_str());
    if (!value) return;
    env->SetStaticObjectField(build, id, value);
    env->DeleteLocalRef(value);
    __android_log_print(ANDROID_LOG_INFO, "VirtualDevice", "Build.%s = %s", field, found->second.c_str());
}
}

extern "C" JNIEXPORT void JNICALL
Java_top_niunaijun_blackbox_core_NativeCore_setVirtualDeviceProperties(
        JNIEnv* env, jclass, jobjectArray keys, jobjectArray values) {
    if (configured || !keys || !values) return;
    jsize count = env->GetArrayLength(keys);
    if (count != env->GetArrayLength(values)) return;
    for (jsize i = 0; i < count; ++i) {
        auto key = static_cast<jstring>(env->GetObjectArrayElement(keys, i));
        auto value = static_cast<jstring>(env->GetObjectArrayElement(values, i));
        if (key && value) {
            const char* k = env->GetStringUTFChars(key, nullptr);
            const char* v = env->GetStringUTFChars(value, nullptr);
            if (k && v && (std::strncmp(k, "ro.product.", 11) == 0
                    || std::strcmp(k, "ro.soc.model") == 0
                    || std::strcmp(k, "ro.soc.manufacturer") == 0)) properties[k] = v;
            if (k) env->ReleaseStringUTFChars(key, k);
            if (v) env->ReleaseStringUTFChars(value, v);
        }
        if (key) env->DeleteLocalRef(key);
        if (value) env->DeleteLocalRef(value);
        if (env->ExceptionCheck()) return;
    }
    configured = true;
    if (properties.empty()) return;

    void* libc = dlopen("libc.so", RTLD_NOW | RTLD_LOCAL);
    void* get = libc ? dlsym(libc, "__system_property_get") : nullptr;
    if (get) {
        int result = DobbyHook(get, reinterpret_cast<void*>(propertyGet), reinterpret_cast<void**>(&originalGet));
        __android_log_print(ANDROID_LOG_INFO, "VirtualDevice", "Hook property_get: %d", result);
    }
    void* read = libc ? dlsym(libc, "__system_property_read_callback") : nullptr;
    if (read) {
        int result = DobbyHook(read, reinterpret_cast<void*>(propertyReadCallback), reinterpret_cast<void**>(&originalReadCallback));
        __android_log_print(ANDROID_LOG_INFO, "VirtualDevice", "Hook property_read_callback: %d", result);
    }

    // android.os.Build was already initialized by the host before properties were hooked.
    jclass build = env->FindClass("android/os/Build");
    if (!build) return;
    setBuildField(env, build, "MODEL", "ro.product.model");
    setBuildField(env, build, "BRAND", "ro.product.brand");
    setBuildField(env, build, "MANUFACTURER", "ro.product.manufacturer");
    setBuildField(env, build, "DEVICE", "ro.product.device");
    setBuildField(env, build, "PRODUCT", "ro.product.name");
    setBuildField(env, build, "BOARD", "ro.product.board");
    setBuildField(env, build, "SOC_MODEL", "ro.soc.model");
    setBuildField(env, build, "SOC_MANUFACTURER", "ro.soc.manufacturer");
    env->DeleteLocalRef(build);
    __android_log_print(ANDROID_LOG_INFO, "VirtualDevice", "Guest device properties configured: %zu", properties.size());
}
