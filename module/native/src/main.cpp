#include <sys/types.h>
#include "zygisk.hpp"
#include "hooks.h"
#include "cpu_file.h"
#include "engine/device/device.h"
#include "engine/device/overrides.h"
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
class GameModule : public zygisk::ModuleBase {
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
        if (!game_module::validPackage(package)) {
            package = read(args->nice_name);
            package = package.substr(0, package.find(':'));
        }
        target_ = game_module::loadSettings(api_, package.c_str(), uint32_t(args->uid));
        if (target_) MODULE_INFO("[Zygisk] preAppSpecialize target=%s", game_module::packageName());
        if (!target_) api_->setOption(zygisk::DLCLOSE_MODULE_LIBRARY);
    }
    void postAppSpecialize(const zygisk::AppSpecializeArgs*) override {
        if (!target_) return;
        MODULE_INFO("[Zygisk] postAppSpecialize target=%s", game_module::packageName());
        game_module::initializeDobby();
        robian::device::hookProperties();
        game_module::cpu::registerHooks();
        game_module::installHooks();
        // android.os.Build was filled in zygote, before the property hooks.
        (void)game_module::overrides::applyBuildFields(env_);
        if (game_module::settings().screen.fields || game_module::frameIntervalNs() ||
            !robian::device::config().empty() || game_module::host::wantsDisplayInfo()) {
            (void)game_module::screen::installJavaHooks(env_);
        }
        game_module::host::startEngine();
    }
    void preServerSpecialize(zygisk::ServerSpecializeArgs*) override {
        api_->setOption(zygisk::DLCLOSE_MODULE_LIBRARY);
    }

private:
    zygisk::Api* api_ = nullptr;
    JNIEnv* env_ = nullptr;
    bool target_ = false;
};
REGISTER_ZYGISK_MODULE(GameModule)
REGISTER_ZYGISK_COMPANION(game_module::settingsCompanion)
