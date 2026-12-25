



#include "RuntimeHook.h"
#import "JniHook/JniHook.h"
#include "BoxCore.h"
#include <android/log.h>
#include <cerrno>

// Runtime.nativeLoad returns a non-null error string on failure. Do not consume dlerror().
static void reportLoadFailure(JNIEnv* env, const char* name, jstring result) {
    if (!result || env->ExceptionCheck()) return;
    const int saved = errno;
    const char* error = env->GetStringUTFChars(result, nullptr);
    if (error) {
        __android_log_print(ANDROID_LOG_ERROR, "GuestCrashEvidence", "nativeLoad failed: %.512s | %.1024s", name ? name : "(null)", error);
        env->ReleaseStringUTFChars(result, error);
    } else if (env->ExceptionCheck()) {
        // Only clear an exception created by diagnostic string conversion.
        env->ExceptionClear();
    }
    errno = saved;
}

HOOK_JNI(jstring, nativeLoad, JNIEnv *env, jobject obj, jstring name, jobject class_loader) {
    const char *nameC = env->GetStringUTFChars(name, JNI_FALSE);
    ALOGD("nativeLoad: %s", nameC);
    jstring result = orig_nativeLoad(env, obj, name, class_loader);
    reportLoadFailure(env, nameC, result);
    env->ReleaseStringUTFChars(name, nameC);
    return result;
}

HOOK_JNI(jstring, nativeLoad2, JNIEnv *env, jobject obj, jstring name, jobject class_loader,
         jobject caller) {
    const char *nameC = env->GetStringUTFChars(name, JNI_FALSE);
    ALOGD("nativeLoad: %s", nameC);
    jstring result = orig_nativeLoad2(env, obj, name, class_loader, caller);
    reportLoadFailure(env, nameC, result);
    env->ReleaseStringUTFChars(name, nameC);
    return result;
}

void RuntimeHook::init(JNIEnv *env) {
    const char *className = "java/lang/Runtime";
    if (BoxCore::getApiLevel() >= __ANDROID_API_Q__) {
        JniHook::HookJniFun(env, className, "nativeLoad",
                            "(Ljava/lang/String;Ljava/lang/ClassLoader;Ljava/lang/Class;)Ljava/lang/String;",
                            (void *) new_nativeLoad2,
                            (void **) (&orig_nativeLoad2), true);
    } else {
        JniHook::HookJniFun(env, className, "nativeLoad",
                            "(Ljava/lang/String;Ljava/lang/ClassLoader;)Ljava/lang/String;",
                            (void *) new_nativeLoad,
                            (void **) (&orig_nativeLoad), true);
    }
}
