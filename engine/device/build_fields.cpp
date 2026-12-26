// android.os.Build is filled before the property hooks: its fields take the
// prop> overrides here.
#include "device.h"
#include "overrides.h"
#include <android/log.h>

namespace robian::device {
int applyBuildFields(JNIEnv* env) {
    // Same table as PropertyOverrides.applyBuildFields in Java.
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
    if (!count(Kind::Property)) return 0;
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
            const Rule* rule = find(Kind::Property, field[0]);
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
                __android_log_print(ANDROID_LOG_INFO, "VirtualDevice", "Build.%s = %s", field[1], rule->value.c_str());
            } else {
                env->ExceptionClear();
                __android_log_print(ANDROID_LOG_WARN, "VirtualDevice", "Build.%s unavailable on this Android version",
                                    field[1]);
            }
        }
    }
    env->PopLocalFrame(nullptr);
    return applied;
}
}  // namespace robian::device
