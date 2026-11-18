#include <sys/types.h>
#include "zygisk.hpp"
#include "config.h"
#include "hooks.h"
#include "gpu_name.h"
#include "cpu_file.h"
#include "overrides/config.h"
#include "settings.h"
#include "fps_limiter.h"
#include "profile_config.h"
#include "screen/screen.h"
#include <string>
#ifdef RTX_FRAME_GENERATION
#include "framegen/framegen.h"
#include "lsfg/gles.h"
#endif
#ifndef RTX_GPU_NAME_ONLY
#include "lod.h"
#include "shaders.h"
#include "geometry.h"
#include "frame_pacing.h"
#include "resolution.h"
#endif
#include "log.h"

class RtxModule : public zygisk::ModuleBase {
public:
    void onLoad(zygisk::Api *api, JNIEnv *env) override { api_ = api; env_ = env; }
    void preAppSpecialize(zygisk::AppSpecializeArgs *args) override {
        auto read = [&](jstring value) {
            std::string result;
            if (!value) return result;
            const char *text = env_->GetStringUTFChars(value, nullptr);
            if (text) { result = text; env_->ReleaseStringUTFChars(value, text); }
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
        if (target_) RTX_INFO("[Zygisk] preAppSpecialize target=%s", rtx::packageName());
        if (!target_) api_->setOption(zygisk::DLCLOSE_MODULE_LIBRARY);
    }
    void postAppSpecialize(const zygisk::AppSpecializeArgs *) override {
        if (!target_) return;
        RTX_INFO("[Zygisk] postAppSpecialize target=%s", rtx::packageName());
        RTX_INFO("[Install] Root Game Turbo v40 profile active");
#ifdef RTX_GPU_NAME_ONLY
#ifdef RTX_FRAME_GENERATION
        RTX_INFO("[Config] GPU profile + Vulkan/GLES frameGen=x%u backend=%s; MAILBOX generation=%d adaptive=%d; fps_limit=%u; screenFields=0x%x LOD=0 shaders=0 geometry=0",
            rtx::framegenMultiplier(), rtx::settings().nullFg ? "null_fg" : rtx::settings().lsfg.engine == rtx::lsfg::Lossless ? "lsfg" : rtx::settings().lsfg.engine == rtx::lsfg::Legacy ? "legacy" : "off", int(rtx::config::framegenAllowMailbox), int(rtx::frameLimitHz() <= 0 && !rtx::settings().nullFg && (rtx::settings().lsfg.engine == rtx::lsfg::Lossless ? rtx::settings().lsfg.adaptive : rtx::config::framegenAdaptive)), rtx::settings().fpsLimit, rtx::settings().screen.fields);
        RTX_INFO("[Config] effectiveFpsTarget=%.3f generationPolicyAllowed=%d targetGuard=%d motionBlur=%d strength=%.2f; SCREEN_MODES does not configure an FPS target",
            rtx::frameLimitHz(), int(rtx::framegenPolicyAllowsGeneration()), int(rtx::frameLimitHz() > 0), int(rtx::motionBlurEnabled()), rtx::settings().motionBlurStrength);
#else
        RTX_INFO("[Config] GPU profile; screenFields=0x%x LOD=0 shaders=0 geometry=0 framePacing=0", rtx::settings().screen.fields);
#endif
#else
        RTX_INFO("[Config] fragmentMediump=%d vertexDistanceCulling=%d geometryLOD=%d",
            rtx::config::fragmentMediump, rtx::config::vertexDistanceCulling, rtx::config::geometryLod);
#endif
        rtx::initializeDobby();
        rtx::registerGpuNameHooks();
        rtx::overrides::registerPropertyHooks();
        rtx::cpu::registerHooks();
        rtx::screen::registerRenderResolutionHooks();
        rtx::registerFrameLimitHooks();
#ifdef RTX_FRAME_GENERATION
        rtx::registerFrameGenerationHooks();
        rtx::lsfg::gles::registerHooks();
#endif
#ifndef RTX_GPU_NAME_ONLY
        rtx::registerLodHooks();
        rtx::registerShaderHooks();
        rtx::registerGeometryHooks();
        rtx::registerFramePacingHooks();
        rtx::registerResolutionHooks();
#endif
        rtx::installHooks();
        if (rtx::settings().screen.fields || rtx::frameIntervalNs() || !rtx::overrides::config().empty()) {
            (void)rtx::screen::installJavaHooks(env_);
        }
        if (rtx::settings().screen.fields || rtx::frameIntervalNs()) {
            (void)rtx::screen::installNativeSurfaceHooks(api_, env_);
        }
#ifdef RTX_FRAME_GENERATION
        rtx::finishFrameGenerationSetup();
        rtx::lsfg::gles::finishHooks();
#endif
#ifndef RTX_GPU_NAME_ONLY
        if (!rtx::settings().screen.fields && !rtx::frameIntervalNs()) {
            (void)installNativeSurfaceHooks(api_, env_);
            (void)installSurfaceViewHook(env_);
        }
#endif
    }
    void preServerSpecialize(zygisk::ServerSpecializeArgs *) override {
        api_->setOption(zygisk::DLCLOSE_MODULE_LIBRARY);
    }
private:
    zygisk::Api *api_ = nullptr;
    JNIEnv *env_ = nullptr;
    bool target_ = false;
};
REGISTER_ZYGISK_MODULE(RtxModule)
REGISTER_ZYGISK_COMPANION(rtx::settingsCompanion)
