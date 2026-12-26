#include "java_hooks.h"
#include "engine/device/overrides.h"
#include "../log.h"

namespace game_module::overrides {
namespace {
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
int setup(JNIEnv* env, jobject loader, jmethodID load, const JNINativeMethod* bridge) {
    jstring name = env->NewStringUTF("com.yassernull.robiangameturbo.overrides.OverrideHooks");
    if (!name) return 0;
    auto helper = static_cast<jclass>(env->CallObjectMethod(loader, load, name));
    if (!helper || env->ExceptionCheck()) return 0;
    if (env->RegisterNatives(helper, bridge, 2) != JNI_OK) return 0;
    JNINativeMethod fieldSetter{const_cast<char*>("setStaticString"),
                                const_cast<char*>("(Ljava/lang/Class;Ljava/lang/String;Ljava/lang/String;)Z"),
                                reinterpret_cast<void*>(setStaticString)};
    if (env->RegisterNatives(helper, &fieldSetter, 1) != JNI_OK) return 0;
    jmethodID install = env->GetStaticMethodID(helper, "install", "([B)I");
    if (!install) return 0;
    auto payload = robian::device::encode(robian::device::config());
    auto bytes = env->NewByteArray(jsize(payload.size()));
    if (!bytes) return 0;
    env->SetByteArrayRegion(bytes, 0, jsize(payload.size()), reinterpret_cast<const jbyte*>(payload.data()));
    if (env->ExceptionCheck()) return 0;
    return env->CallStaticIntMethod(helper, install, bytes);
}
}  // namespace
int applyBuildFields(JNIEnv* env) {
    // Same table as PropertyOverrides.applyBuildFields in the embedded DEX.
    static constexpr const char* fields[][2] = {
        {"ro.product.model", "MODEL"},
        {"ro.product.manufacturer", "MANUFACTURER"},
        {"ro.product.brand", "BRAND"},
        {"ro.product.device", "DEVICE"},
        {"ro.product.name", "PRODUCT"},
        {"ro.product.board", "BOARD"},
        {"ro.hardware", "HARDWARE"},
        {"ro.bootloader", "BOOTLOADER"},
        {"ro.build.id", "ID"},
        {"ro.build.display.id", "DISPLAY"},
        {"ro.build.fingerprint", "FINGERPRINT"},
        {"ro.build.tags", "TAGS"},
        {"ro.build.type", "TYPE"},
        {"ro.build.user", "USER"},
        {"ro.build.host", "HOST"},
        {"ro.soc.model", "SOC_MODEL"},
        {"ro.soc.manufacturer", "SOC_MANUFACTURER"},
    };
    if (!robian::device::count(robian::device::Kind::Property)) return 0;
    if (env->PushLocalFrame(32) != JNI_OK) {
        env->ExceptionClear();
        return 0;
    }
    int applied = 0;
    jclass build = env->FindClass("android/os/Build");
    if (!build || env->ExceptionCheck()) {
        env->ExceptionClear();
    } else {
        for (const auto& field : fields) {
            const robian::device::Rule* rule = robian::device::find(robian::device::Kind::Property, field[0]);
            if (!rule) continue;
            jstring value = env->NewStringUTF(rule->value.c_str());
            if (!value || env->ExceptionCheck()) {
                env->ExceptionClear();
                continue;
            }
            jfieldID id = env->GetStaticFieldID(build, field[1], "Ljava/lang/String;");
            if (!id || env->ExceptionCheck())
                env->ExceptionClear();
            else
                env->SetStaticObjectField(build, id, value);
            if (id && !env->ExceptionCheck()) {
                ++applied;
                MODULE_INFO("[PropSpoof] Build.%s set", field[1]);
            } else {
                env->ExceptionClear();
                MODULE_WARN("[PropSpoof] Build.%s unavailable on this Android version", field[1]);
            }
        }
    }
    env->PopLocalFrame(nullptr);
    return applied;
}
int installJavaHooks(JNIEnv* env, jobject loader, jmethodID load, const JNINativeMethod* bridge) {
    if (robian::device::config().empty()) return 0;
    if (env->PushLocalFrame(32) != JNI_OK) {
        env->ExceptionClear();
        return 0;
    }
    int result = setup(env, loader, load, bridge);
    if (env->ExceptionCheck()) {
        env->ExceptionDescribe();
        env->ExceptionClear();
        MODULE_WARN("[Overrides] Java setup failed; native property hooks remain independent");
        result = 0;
    }
    env->PopLocalFrame(nullptr);
    return result;
}
}  // namespace game_module::overrides
