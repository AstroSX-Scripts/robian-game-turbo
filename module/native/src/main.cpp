#include <sys/types.h>
#include "zygisk.hpp"
#include "hooks.h"
#include "cpu_file.h"
#include "overrides/config.h"
#include "overrides/java_hooks.h"
#include "settings.h"
#include "fps_limiter.h"
#include "profile_config.h"
#include "engine_host.h"
#include "screen/screen.h"
#include <string>
#include "log.h"

// Zygisk host for the shared graphics engine. The engine installs its own
// EGL/Vulkan hooks; this class only reads the profile and starts it, next to the
// module's host services (system properties, cpuinfo, Java display hooks).
class RtxModule : public zygisk::ModuleBase {
public:
    void onLoad(zygisk::Api* api, JNIEnv* env) override {
        api_ = api;
        env_ = env;
    }
    void preAppSpecialize(zygisk::AppSpecializeArgs* args) override {
        auto read = [&](jstring value) {
            std::string result;
            if (!value) return result;
            const char* text = env_->GetStringUTFChars(value, nullptr);
            if (text) {
                result = text;
                env_->ReleaseStringUTFChars(value, text);
            }
            return result;
        };
        std::string package = read(args->app_data_dir);
        while (!package.empty() && package.back() == '/') package.pop_back();
        if (!package.empty()) package = package.substr(package.find_last_of('/') + 1);
        if (!rtx::validPackage(package)) {
            package = read(args->nice_name);
            package = package.substr(0, package.find(':'));
        }
        target_ = rtx::loadSettings(api_, package.c_str(), uint32_t(args->uid));
        if (target_) MODULE_INFO("[Zygisk] preAppSpecialize target=%s", rtx::packageName());
        if (!target_) api_->setOption(zygisk::DLCLOSE_MODULE_LIBRARY);
    }
    void postAppSpecialize(const zygisk::AppSpecializeArgs*) override {
        if (!target_) return;
        MODULE_INFO("[Zygisk] postAppSpecialize target=%s", rtx::packageName());
        rtx::initializeDobby();
        rtx::overrides::registerPropertyHooks();
        rtx::cpu::registerHooks();
        rtx::installHooks();
        // android.os.Build was filled in zygote, before the property hooks.
        (void)rtx::overrides::applyBuildFields(env_);
        if (rtx::settings().screen.fields || rtx::frameIntervalNs() || !rtx::overrides::config().empty() ||
            rtx::host::wantsDisplayInfo()) {
            (void)rtx::screen::installJavaHooks(env_);
        }
        rtx::host::startEngine();
    }
    void preServerSpecialize(zygisk::ServerSpecializeArgs*) override {
        api_->setOption(zygisk::DLCLOSE_MODULE_LIBRARY);
    }

private:
    zygisk::Api* api_ = nullptr;
    JNIEnv* env_ = nullptr;
    bool target_ = false;
};
REGISTER_ZYGISK_MODULE(RtxModule)
REGISTER_ZYGISK_COMPANION(rtx::settingsCompanion)
