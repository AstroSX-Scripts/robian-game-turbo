// Puts RenderTap's wrappers on the exports of libEGL, libGLESv2/v3 and
// libvulkan. Engine builds only (needs Dobby through Hook.h).
#include "RenderTapInternal.h"
#include "../Hook.h"
#include <android/log.h>
#include <dlfcn.h>
#include <mutex>
#include <string>

namespace rgt::render_tap {
namespace {
struct Result {
    int hooked = 0, engine = 0, missing = 0, failed = 0;
    std::string engineNames;
};

void hookTable(const Table& table, void* const* libraries, int libraryCount, Result& result) {
    for (int i = 0; i < table.count; ++i) {
        const char* name = table.entries[i].name;
        void* symbol = nullptr;
        for (int l = 0; l < libraryCount && !symbol; ++l)
            if (libraries[l]) symbol = dlsym(libraries[l], name);
        if (!symbol) {
            ++result.missing;
            continue;
        }
        // The engine's own hooks come first; their functions are not wrapped
        // (frame ends come from the engine's swap and present hooks instead).
        if (engine::isHooked(symbol)) {
            ++result.engine;
            if (result.engineNames.size() < 900) result.engineNames += std::string(" ") + name;
            table.originals[i][0] = nullptr;
            continue;
        }
        void* trampoline = nullptr;
        if (engine::hookFunction(symbol, table.entries[i].wrapper[0], &trampoline, "render_tap") != 0 || !trampoline) {
            ++result.failed;
            __android_log_print(ANDROID_LOG_WARN, "RenderTap", "hook %s at %p failed", name, symbol);
            continue;
        }
        table.originals[i][0] = trampoline;
        table.targets[i] = symbol;
        ++result.hooked;
    }
}
}  // namespace

void install() {
    if (!enabled()) return;
    static std::once_flag once;
    std::call_once(once, [] {
        void* egl[] = {dlopen("libEGL.so", RTLD_NOW | RTLD_LOCAL)};
        // libGLESv3 is usually the same library as libGLESv2; where it is a
        // copy with its own addresses, only v2's functions are wrapped (one
        // export slot per name) and v3's go through eglGetProcAddress routing.
        void* gles[] = {dlopen("libGLESv2.so", RTLD_NOW | RTLD_LOCAL), dlopen("libGLESv3.so", RTLD_NOW | RTLD_LOCAL)};
        void* vulkan[] = {dlopen("libvulkan.so", RTLD_NOW | RTLD_LOCAL)};
        Result result;
        hookTable(eglTable(), egl, 1, result);
        hookTable(glesTable(), gles, 2, result);
        hookTable(vulkanTable(), vulkan, 1, result);
        emitf("installed: %d functions wrapped, %d left to the engine's hooks, %d not exported (reached through proc-address routing), %d failed",
              result.hooked, result.engine, result.missing, result.failed);
        if (!result.engineNames.empty()) emitf("engine hooks:%s", result.engineNames.c_str());
    });
}

}  // namespace rgt::render_tap
