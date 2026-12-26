



#include <jni.h>
#include "JniHook.h"
#include "Log.h"
#include "ArtMethod.h"
#include "Utils/HookGate.h"

static struct {
    int api_level;
    unsigned int art_field_size;
    int art_field_flags_offset;

    unsigned int art_method_size;
    int art_method_flags_offset;
    int art_method_native_offset;

    int class_flags_offset;

    jclass method_utils_class;
    jmethodID get_method_desc_id;
    jmethodID get_method_declaring_class_id;
    jmethodID get_method_name_id;

} HookEnv;
static bool artReady = false;
static bool fieldReady = false;
static bool probeFailed(JNIEnv *env) {
    if (!env->ExceptionCheck()) return false;
    env->ExceptionClear();
    return true;
}

inline static uint32_t GetAccessFlags(const char *art_method) {
    return *reinterpret_cast<const uint32_t *>(art_method + HookEnv.art_method_flags_offset);
}

inline static bool SetAccessFlags(char *art_method, uint32_t flags) {
    *reinterpret_cast<uint32_t *>(art_method + HookEnv.art_method_flags_offset) = flags;
    return true;
}

inline static bool AddAccessFlag(char *art_method, uint32_t flag) {
    uint32_t old_flag = GetAccessFlags(art_method);
    uint32_t new_flag = old_flag | flag;
    return new_flag != old_flag && SetAccessFlags(art_method, new_flag);
}

inline static bool ClearAccessFlag(char *art_method, uint32_t flag) {
    uint32_t old_flag = GetAccessFlags(art_method);
    uint32_t new_flag = old_flag & ~flag;
    return new_flag != old_flag && SetAccessFlags(art_method, new_flag);
}

inline static bool HasAccessFlag(char *art_method, uint32_t flag) {
    uint32_t flags = GetAccessFlags(art_method);
    ALOGD("AccessFlag:flags = 0x%x,flag = 0x%x",flags,flag);
    return (flags & flag) == flag;
}


inline static bool IsNativeMethod(char *art_method) {
    try {
        return HasAccessFlag(art_method, kAccNative);
    } catch (...) {
        ALOGD("NativeCore: Error checking native method flag, assuming not native");
        return false;
    }
}

inline static bool ClearFastNativeFlag(char *art_method) {
    
    return HookEnv.api_level < __ANDROID_API_P__ && ClearAccessFlag(art_method, kAccFastNative);
}

static void *GetArtMethod(JNIEnv *env, jclass clazz, jmethodID methodId, bool isStatic = true) {
    if (!clazz || !methodId || env->ExceptionCheck()) return nullptr;
    if (HookEnv.api_level < __ANDROID_API_Q__) return methodId;
    jclass executable = env->FindClass("java/lang/reflect/Executable");
    if (probeFailed(env) || !executable) return nullptr;
    jfieldID artId = env->GetFieldID(executable, "artMethod", "J");
    if (probeFailed(env) || !artId) { env->DeleteLocalRef(executable); return nullptr; }
    jobject method = env->ToReflectedMethod(clazz, methodId, isStatic);
    if (probeFailed(env) || !method) { env->DeleteLocalRef(executable); return nullptr; }
    jlong value = env->GetLongField(method, artId);
    bool failed = probeFailed(env);
    env->DeleteLocalRef(method);
    env->DeleteLocalRef(executable);
    return failed ? nullptr : reinterpret_cast<void *>(value);
}

static void *GetFieldMethod(JNIEnv *env, jobject field) {
    if (!field || env->ExceptionCheck()) return nullptr;
    if (HookEnv.api_level < __ANDROID_API_Q__) return env->FromReflectedField(field);
    jclass fieldClass = env->FindClass("java/lang/reflect/Field");
    if (probeFailed(env) || !fieldClass) return nullptr;
    jmethodID id = env->GetMethodID(fieldClass, "getArtField", "()J");
    if (probeFailed(env) || !id) { env->DeleteLocalRef(fieldClass); return nullptr; }
    jlong value = env->CallLongMethod(field, id);
    bool failed = probeFailed(env);
    env->DeleteLocalRef(fieldClass);
    return failed ? nullptr : reinterpret_cast<void *>(value);
}

bool CheckFlags(void *artMethod) {
    char *method = static_cast<char *>(artMethod);
    
    
    try {
        if (!HasAccessFlag(method, kAccNative)) {
            ALOGD("Method is not native, skipping hook");
            return false;
        }
        ClearFastNativeFlag(method);
        return true;
    } catch (...) {
        ALOGD("Error checking method flags, assuming not native");
        return false;
    }
}

void JniHook::HookJniFun(JNIEnv *env, jobject java_method, void *new_fun,
                         void **orig_fun, bool is_static) {
    if (!artReady || !java_method || env->ExceptionCheck()) return;
    jstring names[3] = {};
    const char *values[3] = {};
    jmethodID ids[] = {HookEnv.get_method_declaring_class_id, HookEnv.get_method_name_id, HookEnv.get_method_desc_id};
    bool ok = true;
    for (int i = 0; i < 3; ++i) {
        names[i] = reinterpret_cast<jstring>(env->CallStaticObjectMethod(HookEnv.method_utils_class, ids[i], java_method));
        if (probeFailed(env) || !names[i]) { ok = false; break; }
        values[i] = env->GetStringUTFChars(names[i], nullptr);
        if (probeFailed(env) || !values[i]) { ok = false; break; }
    }
    if (ok) HookJniFun(env, values[0], values[1], values[2], new_fun, orig_fun, is_static);
    for (int i = 0; i < 3; ++i) {
        if (values[i]) env->ReleaseStringUTFChars(names[i], values[i]);
        if (names[i]) env->DeleteLocalRef(names[i]);
    }
}

void
JniHook::HookJniFun(JNIEnv *env, const char *class_name, const char *method_name, const char *sign,
                    void *new_fun, void **orig_fun, bool is_static) {
    // Settings > Java hooks off: Java natives keep their own code, as when ART calibration fails.
    if (!artReady || virtualJavaHooksDisabled() || !class_name || !method_name || !sign || !new_fun || !orig_fun ||
        env->ExceptionCheck()) {
        return;
    }
    jclass clazz = env->FindClass(class_name);
    if (!clazz) {
        ALOGD("findClass fail: %s %s", class_name, method_name);
        env->ExceptionClear();
        return;
    }
    jmethodID method = nullptr;
    if (is_static) {
        method = env->GetStaticMethodID(clazz, method_name, sign);
    } else {
        method = env->GetMethodID(clazz, method_name, sign);
    }
    if (!method) {
        env->ExceptionClear();
        ALOGD("get method id fail: %s %s", class_name, method_name);
        env->DeleteLocalRef(clazz);
        return;
    }
    JNINativeMethod gMethods[] = {
            {method_name, sign, (void *) new_fun},
    };

    auto artMethod = reinterpret_cast<uintptr_t *>(GetArtMethod(env, clazz, method, is_static));
    if (!artMethod || !IsNativeMethod(reinterpret_cast<char *>(artMethod))) {
        env->DeleteLocalRef(clazz);
        return;
    }
    auto raw = reinterpret_cast<void *>(artMethod[HookEnv.art_method_native_offset]);
    if (!raw || raw == new_fun) { env->DeleteLocalRef(clazz); return; }
    auto oldFlags = GetAccessFlags(reinterpret_cast<char *>(artMethod));
    auto previous = *orig_fun;
    *orig_fun = raw;
    ClearFastNativeFlag(reinterpret_cast<char *>(artMethod));
    int result = env->RegisterNatives(clazz, gMethods, 1);
    bool failed = probeFailed(env);
    env->DeleteLocalRef(clazz);
    if (result < 0 || failed) {
        SetAccessFlags(reinterpret_cast<char *>(artMethod), oldFlags);
        *orig_fun = previous;
        ALOGE("JNI hook registration failed: %s.%s", class_name, method_name);
        return;
    }
    
    if (HookEnv.api_level == __ANDROID_API_O__ || HookEnv.api_level == __ANDROID_API_O_MR1__) {
        AddAccessFlag((char *) artMethod, kAccFastNative);
    }
    ALOGD("register class：%s, method：%s success!", class_name, method_name);
}

__attribute__((section (".mytext")))  JNICALL void native_offset
        (JNIEnv *env, jclass obj) {
}

__attribute__((section (".mytext")))  JNICALL void native_offset2
        (JNIEnv *env, jclass obj) {
}

__attribute__((section (".mytext")))  JNICALL void set_method_accessible
        (JNIEnv *env, jclass obj, jclass clazz, jobject method) {
    if (!artReady || !method || env->ExceptionCheck()) return;
    jmethodID methodId = env->FromReflectedMethod(method);
    if (probeFailed(env) || !methodId) return;
    jclass methodClass = env->GetObjectClass(method);
    if (probeFailed(env) || !methodClass) return;
    jmethodID modifiers = env->GetMethodID(methodClass, "getModifiers", "()I");
    if (probeFailed(env) || !modifiers) { env->DeleteLocalRef(methodClass); return; }
    jint flags = env->CallIntMethod(method, modifiers);
    bool failed = probeFailed(env);
    env->DeleteLocalRef(methodClass);
    if (failed) return;
    char *art_method = static_cast<char *>(GetArtMethod(env, clazz, methodId, (flags & kAccStatic) != 0));
    if (!art_method) return;
    AddAccessFlag(art_method, kAccPublic);
    if (HookEnv.api_level >= __ANDROID_API_Q__) {
        AddAccessFlag(art_method, kAccPublicApi);
    }
}

__attribute__((section (".mytext")))  JNICALL void set_field_accessible
        (JNIEnv *env, jclass obj, jclass clazz, jobject field) {
    if (!fieldReady) return;
    char *artField = static_cast<char *>(GetFieldMethod(env, field));
    if (!artField) return;
    AddAccessFlag(artField, kAccPublic);
    if (HookEnv.api_level >= __ANDROID_API_Q__) {
        AddAccessFlag(artField, kAccPublicApi);
    }
    ClearAccessFlag(artField, kAccFinal);
}

void registerNative(JNIEnv *env) {
    jclass clazz = env->FindClass("top/niunaijun/jnihook/jni/JniHook");
    if (probeFailed(env) || !clazz) return;
    JNINativeMethod gMethods[] = {
            {"nativeOffset",  "()V",                                            (void *) native_offset},
            {"nativeOffset2", "()V",                                            (void *) native_offset2},
            {"setAccessible", "(Ljava/lang/Class;Ljava/lang/reflect/Method;)V", (void *) set_method_accessible},
            {"setAccessible", "(Ljava/lang/Class;Ljava/lang/reflect/Field;)V",  (void *) set_field_accessible},
    };
    int result = env->RegisterNatives(clazz, gMethods, sizeof(gMethods) / sizeof(gMethods[0]));
    if (probeFailed(env) || result < 0) ALOGE("jni register error.");
    env->DeleteLocalRef(clazz);
}

void JniHook::InitJniHook(JNIEnv *env, int api_level) {
    if (artReady || env->ExceptionCheck()) return;
    HookEnv.api_level = api_level;
    fieldReady = false;
    registerNative(env);
    jclass clazz = env->FindClass("top/niunaijun/jnihook/jni/JniHook");
    if (probeFailed(env) || !clazz) return;
    jmethodID first = env->GetStaticMethodID(clazz, "nativeOffset", "()V");
    if (probeFailed(env) || !first) { env->DeleteLocalRef(clazz); return; }
    jmethodID second = env->GetStaticMethodID(clazz, "nativeOffset2", "()V");
    if (probeFailed(env) || !second) { env->DeleteLocalRef(clazz); return; }
    uintptr_t a = reinterpret_cast<uintptr_t>(GetArtMethod(env, clazz, first));
    uintptr_t b = reinterpret_cast<uintptr_t>(GetArtMethod(env, clazz, second));
    size_t stride = a > b ? a - b : b - a;
    if (!a || !b || stride < 16 || stride > 128 || stride % sizeof(uintptr_t)) {
        ALOGE("Unverified ART method stride; disabling JNI hooks");
        env->DeleteLocalRef(clazz); return;
    }
    HookEnv.art_method_size = stride;
    auto m1 = reinterpret_cast<const uintptr_t *>(a);
    auto m2 = reinterpret_cast<const uintptr_t *>(b);
    int nativeIndex = -1;
    for (size_t i = 1; i < stride / sizeof(uintptr_t); ++i) {
        if (m1[i] == reinterpret_cast<uintptr_t>(native_offset) &&
            m2[i] == reinterpret_cast<uintptr_t>(native_offset2)) {
            if (nativeIndex >= 0) { nativeIndex = -1; break; }
            nativeIndex = static_cast<int>(i);
        }
    }
    const uint32_t stable = kAccPublic | kAccStatic | kAccNative | kAccFinal;
    const uint32_t mask = 0x0000FFFF;
    int flagsOffset = -1;
    auto f1 = reinterpret_cast<const uint32_t *>(a);
    auto f2 = reinterpret_cast<const uint32_t *>(b);
    for (size_t i = 1; i < stride / sizeof(uint32_t); ++i) {
        if ((f1[i] & mask) == stable && (f2[i] & mask) == stable) {
            if (flagsOffset >= 0) { flagsOffset = -1; break; }
            flagsOffset = static_cast<int>(i * sizeof(uint32_t));
        }
    }
    if (nativeIndex < 0 || flagsOffset < 0) {
        ALOGE("ART calibration ambiguous; disabling JNI hooks");
        env->DeleteLocalRef(clazz); return;
    }
    HookEnv.art_method_native_offset = nativeIndex;
    HookEnv.art_method_flags_offset = flagsOffset;
    jfieldID fa = env->GetStaticFieldID(clazz, "NATIVE_OFFSET", "I");
    bool fieldError = probeFailed(env);
    jfieldID fb = env->GetStaticFieldID(clazz, "NATIVE_OFFSET_2", "I");
    fieldError = probeFailed(env) || fieldError;
    if (!fieldError && fa && fb) {
        jobject ra = env->ToReflectedField(clazz, fa, true);
        bool raFailed = probeFailed(env);
        jobject rb = env->ToReflectedField(clazz, fb, true);
        bool rbFailed = probeFailed(env);
        uintptr_t x = raFailed ? 0 : reinterpret_cast<uintptr_t>(GetFieldMethod(env, ra));
        uintptr_t y = rbFailed ? 0 : reinterpret_cast<uintptr_t>(GetFieldMethod(env, rb));
        if (ra) env->DeleteLocalRef(ra);
        if (rb) env->DeleteLocalRef(rb);
        size_t fieldStride = x > y ? x - y : y - x;
        if (x && y && fieldStride >= 8 && fieldStride <= 64 && fieldStride % sizeof(uint32_t) == 0) {
            const uint32_t expected = kAccPublic | kAccStatic | kAccFinal;
            auto p = reinterpret_cast<const uint32_t *>(x);
            auto q = reinterpret_cast<const uint32_t *>(y);
            int offset = -1;
            for (size_t i = 1; i < fieldStride / sizeof(uint32_t); ++i) {
                if ((p[i] & mask) == expected && (q[i] & mask) == expected) {
                    if (offset >= 0) { offset = -1; break; }
                    offset = static_cast<int>(i * sizeof(uint32_t));
                }
            }
            if (offset >= 0) {
                HookEnv.art_field_size = fieldStride;
                HookEnv.art_field_flags_offset = offset;
                fieldReady = true;
            }
        }
    }
    env->DeleteLocalRef(clazz);
    jclass utils = env->FindClass("top/niunaijun/jnihook/MethodUtils");
    if (probeFailed(env) || !utils) return;
    HookEnv.get_method_desc_id = env->GetStaticMethodID(utils, "getDesc", "(Ljava/lang/reflect/Method;)Ljava/lang/String;");
    bool failed = probeFailed(env);
    HookEnv.get_method_declaring_class_id = env->GetStaticMethodID(utils, "getDeclaringClass", "(Ljava/lang/reflect/Method;)Ljava/lang/String;");
    failed = probeFailed(env) || failed;
    HookEnv.get_method_name_id = env->GetStaticMethodID(utils, "getMethodName", "(Ljava/lang/reflect/Method;)Ljava/lang/String;");
    failed = probeFailed(env) || failed;
    if (!failed && HookEnv.get_method_desc_id && HookEnv.get_method_declaring_class_id && HookEnv.get_method_name_id) {
        HookEnv.method_utils_class = reinterpret_cast<jclass>(env->NewGlobalRef(utils));
        failed = probeFailed(env);
        artReady = !failed && HookEnv.method_utils_class != nullptr;
    }
    env->DeleteLocalRef(utils);
    ALOGD("ART calibration: method=%d field=%d", artReady, fieldReady);
}
