// Game window sizes, reduced resolution arguments and the diagnostics around them.
#include "internal.h"

namespace robian::screen {
std::map<ANativeWindow*, GameSize> gameSizes;
// The last size a game set on any window. Java can hand the game a new
// ANativeWindow for the same SurfaceView, so the window a size was set on
// is not always the one the next surface is created on.
GameSize lastGameSize{0, 0};
// Size diagnostics are limited: the platform drops a busy game's log lines.
static std::atomic<int> sizeLogBudget{48};
bool sizeLog() { return sizeLogBudget.fetch_sub(1) > 0; }
// Android's own UI renderer (HWUI) runs on the thread "RenderThread".
bool onHwuiRenderThread() {
    char thread[16] = {};
    prctl(PR_GET_NAME, thread, 0, 0, 0);
    return std::strcmp(thread, "RenderThread") == 0;
}  // Engine from the libraries it loaded. Scanned until one is recognized.
// Unity's own touch scaling changed between versions, so its version is part of the
// diagnosis. libunity.so carries it as a string ("4.6.9f1", "2017.4.40f1").
static void logUnityVersion(std::string path) {
    std::thread([path] {
        FILE* file = std::fopen(path.c_str(), "rb");
        if (!file) return;
        std::vector<char> chunk(1 << 20);
        std::string carry;
        bool found = false;
        size_t read;
        while (!found && (read = std::fread(chunk.data(), 1, chunk.size(), file)) > 0) {
            std::string text = carry + std::string(chunk.data(), read);
            for (size_t i = 1; i + 6 < text.size() && !found; ++i) {
                if (text[i - 1] != '\0' || !std::isdigit(static_cast<unsigned char>(text[i]))) continue;
                size_t j = i;
                int parts = 0;
                long major = std::strtol(text.c_str() + i, nullptr, 10);
                while (parts < 3) {
                    size_t start = j;
                    while (j < text.size() && std::isdigit(static_cast<unsigned char>(text[j]))) ++j;
                    if (j == start) break;
                    ++parts;
                    if (parts < 3) {
                        if (j < text.size() && text[j] == '.')
                            ++j;
                        else
                            break;
                    }
                }
                if (parts != 3 || j + 1 >= text.size() || !std::strchr("abfp", text[j])) continue;
                size_t k = j + 1;
                while (k < text.size() && std::isdigit(static_cast<unsigned char>(text[k]))) ++k;
                if (k == j + 1 || k >= text.size() || text[k] != '\0') continue;
                if (!((major >= 3 && major <= 6) || (major >= 2017 && major <= 2100))) continue;
                DIAG("Unity version %s", text.substr(i, k - i).c_str());
                found = true;
            }
            carry = text.size() > 32 ? text.substr(text.size() - 32) : text;
        }
        std::fclose(file);
        if (!found) DIAG("Unity version not found in %s", path.c_str());
    }).detach();
}
const char* engineName() {
    static std::atomic<const char*> found{nullptr};
    static std::atomic<int64_t> nextScanNs{0};
    if (const char* known = found.load()) return known;
    timespec now{};
    clock_gettime(CLOCK_MONOTONIC, &now);
    const int64_t nowNs = int64_t(now.tv_sec) * 1000000000 + now.tv_nsec;
    if (nowNs < nextScanNs.load()) return "unrecognized (Java/custom)";
    nextScanNs = nowNs + 1000000000;
    struct Match {
        const char* library;
        const char* engine;
    };
    static const Match matches[] = {
        {"libunity.so", "Unity"},
        {"libUE4.so", "Unreal 4"},
        {"libUnreal.so", "Unreal 5"},
        {"libgodot_android.so", "Godot"},
        {"libcocos2djs.so", "Cocos2d-x (JS)"},
        {"libcocos2dlua.so", "Cocos2d-x (Lua)"},
        {"libcocos2dcpp.so", "Cocos2d-x"},
        {"libcocos.so", "Cocos Creator"},
        {"libgdx.so", "libGDX"},
        {"libyoyo.so", "GameMaker"},
        {"libmonosgen-2.0.so", "Mono (MonoGame/Xamarin)"},
        {"libmonodroid.so", "Mono (MonoGame/Xamarin)"},
        {"libminecraftpe.so", "Minecraft (Bedrock)"},
        {"libSDL2.so", "SDL2"},
        {"libSDL3.so", "SDL3"},
        {"libDefoldGame.so", "Defold"},
        {"libsolar2d.so", "Solar2D"},
        {"libcorona.so", "Corona"},
        {"libsfml-graphics.so", "SFML"},
        {"libRenPy.so", "Ren'Py"},
    };
    struct Found {
        const char* engine = nullptr;
        std::string path;
    } result;
    dl_iterate_phdr(
        [](dl_phdr_info* info, size_t, void* out) {
            if (!info->dlpi_name) return 0;
            const char* slash = std::strrchr(info->dlpi_name, '/');
            const char* name = slash ? slash + 1 : info->dlpi_name;
            for (const auto& match : matches) {
                if (std::strcmp(name, match.library) == 0) {
                    auto* found = static_cast<Found*>(out);
                    found->engine = match.engine;
                    found->path = info->dlpi_name;
                    return 1;
                }
            }
            return 0;
        },
        &result);
    const char* engine = result.engine;
    if (engine) {
        const char* expected = nullptr;
        if (found.compare_exchange_strong(expected, engine) && std::strcmp(engine, "Unity") == 0)
            logUnityVersion(result.path);
    }
    return engine ? engine : "unrecognized (Java/custom)";
}
const char* surfaceOwner() { return onHwuiRenderThread() ? "HWUI (Android UI)" : "game"; }
std::mutex diagMutex;
std::set<EGLContext> diagContexts;
std::map<EGLContext, int> diagViewports;
std::atomic<int> diagViewportQueries{0};
// Sizes of a native window as the system reports them, not as the hooks below do.
decltype(&ANativeWindow_getWidth) windowWidthOriginal = nullptr;
decltype(&ANativeWindow_getHeight) windowHeightOriginal = nullptr;
int ownWidth(ANativeWindow* window) {
    return windowWidthOriginal ? windowWidthOriginal(window) : ANativeWindow_getWidth(window);
}
int ownHeight(ANativeWindow* window) {
    return windowHeightOriginal ? windowHeightOriginal(window) : ANativeWindow_getHeight(window);
}
// A surface whose own size is the reduced resolution (a SurfaceView fixed to it
// by Java VirtualScreen) is stretched over the screen: |width|, |height| become
// the size it is shown at. False for any other surface.
bool shownAtScreenSize(int& width, int& height) {
    int reducedWidth = requestedWidth.load(), reducedHeight = requestedHeight.load();
    int realWidth = realDisplayWidth.load(), realHeight = realDisplayHeight.load();
    if (reducedWidth <= 0 || realWidth <= 0 || width <= 0 || height <= 0) return false;
    if ((reducedWidth > reducedHeight) != (width > height)) std::swap(reducedWidth, reducedHeight);
    if ((realWidth > realHeight) != (width > height)) std::swap(realWidth, realHeight);
    if (realWidth <= reducedWidth || width > reducedWidth + 2 || height > reducedHeight + 2 ||
        width * 20 < reducedWidth * 17 || height * 20 < reducedHeight * 17)
        return false;
    int scaledWidth = int(std::lround(double(width) * realWidth / reducedWidth));
    int scaledHeight = int(std::lround(double(height) * realHeight / reducedHeight));
    if (std::abs(scaledWidth - realWidth) <= 3 && std::abs(scaledHeight - realHeight) <= 3) {
        scaledWidth = realWidth;
        scaledHeight = realHeight;
    }
    width = scaledWidth;
    height = scaledHeight;
    return true;
}
// Only a window that covers the screen (the game's) is rendered at the reduced
// size. A dialog, popup or toast over it keeps its own size: given the
// screen's reduced size, its drawing would be cropped and shifted.
bool coversScreen(int width, int height) {
    int realWidth = realDisplayWidth.load(), realHeight = realDisplayHeight.load();
    if (realWidth <= 0 || realHeight <= 0) return true;
    if ((realWidth > realHeight) != (width > height)) std::swap(realWidth, realHeight);
    return width * 100 >= realWidth * 85 && height * 100 >= realHeight * 85;
}
// Set when a game is given its resolution in its launch arguments (see
// setEnvironment): it renders at that size, but takes its touches in window
// pixels and maps them itself, as its touch controls are laid out (the GTA
// port's touches landed in the top-left third when scaled). So its window keeps
// answering with its own size and density: told the reduced ones, it laid out
// its controls for a smaller window than its touches come from.
std::atomic<bool> touchesInWindowPixels{false};
std::atomic<bool> nativeActivity{false};
static std::atomic<bool> loggedWindowSize{false};
// A NativeActivity game may size its rendering by its window and nothing else:
// Minecraft through Starling (wgpu) made a full-size Vulkan swapchain although
// its surface's extent and its display were reduced. Android's own renderer and
// the frame generation presenter, which draw on the real window, get its size.
static bool reducedWindowSize(ANativeWindow* window, int& width, int& height) {
    if (!nativeActivity.load() || touchesInWindowPixels.load() || !window || onHwuiRenderThread() ||
        framegen::onPresenterThread())
        return false;
    const int ownW = ownWidth(window), ownH = ownHeight(window);
    width = requestedWidth.load();
    height = requestedHeight.load();
    if (width <= 0 || height <= 0 || ownW <= 0 || ownH <= 0 || !coversScreen(ownW, ownH)) return false;
    if ((ownW > ownH) != (width > height)) std::swap(width, height);
    if (width > ownW || height > ownH || (width == ownW && height == ownH)) return false;
    if (!loggedWindowSize.exchange(true))
        DIAG("NativeActivity window %dx%d reported to the game as %dx%d", ownW, ownH, width, height);
    return true;
}
int32_t gotWindowWidth(ANativeWindow* window) {
    int width = 0, height = 0;
    return reducedWindowSize(window, width, height) ? width : windowWidthOriginal(window);
}
int32_t gotWindowHeight(ANativeWindow* window) {
    int width = 0, height = 0;
    return reducedWindowSize(window, width, height) ? height : windowHeightOriginal(window);
}
// A NativeActivity game scales its interface by its configuration's density.
std::atomic<int> displayDensity{0};
std::atomic<bool> densityFollowsSize{false};
decltype(&AConfiguration_getDensity) configurationDensity = nullptr;
int32_t gotConfigurationDensity(AConfiguration* configuration) {
    const int32_t own = configurationDensity(configuration);
    const int told = displayDensity.load();
    if (densityFollowsSize.load() && touchesInWindowPixels.load()) return own;
    // Not a density: unset, any or none.
    if (told <= 0 || own <= 0 || own >= ACONFIGURATION_DENSITY_ANY) return own;
    return told;
}
// The resolution in a game's launch arguments ("-width=2376 -height=1080"),
// which RAGE (a GTA V port) renders at and sizes its swapchain by. Its
// launcher puts them into an environment variable; one chosen while the
// launcher saw the real display rendered at full size, and laid out the
// settings for the reduced display, drawn zoomed in. It becomes the reduced size.
static bool reducedArgument(std::string& value, const char* name, int size) {
    const std::string key = std::string("-") + name;
    bool changed = false;
    for (size_t at = value.find(key); at != std::string::npos; at = value.find(key, at + key.size())) {
        if (at > 0 && value[at - 1] != ' ') continue;
        size_t digits = at + key.size();
        if (digits >= value.size() || (value[digits] != '=' && value[digits] != ' ')) continue;
        ++digits;
        size_t end = digits;
        while (end < value.size() && std::isdigit(static_cast<unsigned char>(value[end]))) ++end;
        if (end == digits) continue;
        value.replace(digits, end - digits, std::to_string(size));
        changed = true;
    }
    return changed;
}
// The value of "-width" or "-height" in |value|, 0 when it has none.
static int argumentValue(const std::string& value, const char* name) {
    const std::string key = std::string("-") + name;
    for (size_t at = value.find(key); at != std::string::npos; at = value.find(key, at + key.size())) {
        if (at > 0 && value[at - 1] != ' ') continue;
        const size_t digits = at + key.size() + 1;
        if (digits > value.size() || (value[digits - 1] != '=' && value[digits - 1] != ' ')) continue;
        return std::atoi(value.c_str() + digits);
    }
    return 0;
}
decltype(&setenv) setenvOriginal = nullptr;
static std::atomic<int> setenvLogBudget{24};
int setEnvironment(const char* name, const char* value, int overwrite) {
    // Names only: values can hold accounts and tokens.
    if (name && setenvLogBudget.fetch_sub(1) > 0) DIAG("Game environment sets %s", name);
    if (name && value && requestedWidth.load() > 0) {
        std::string arguments(value);
        const int argW = argumentValue(arguments, "width"), argH = argumentValue(arguments, "height");
        if (argW > 0 && argH > 0) {
            // Its launcher now offers the reduced display as native, and lower
            // sizes; whichever is chosen, touches stay in window pixels.
            if (!touchesInWindowPixels.exchange(true))
                DIAG("Game launch arguments in %s: -width=%d -height=%d; touches stay in window pixels", name, argW,
                     argH);
            int width = requestedWidth.load(), height = requestedHeight.load();
            if ((argW > argH) != (width > height)) std::swap(width, height);
            // A size chosen while the launcher still saw the real display.
            if (argW > width && argH > height && coversScreen(argW, argH) &&
                reducedArgument(arguments, "width", width) && reducedArgument(arguments, "height", height)) {
                DIAG("Game launch arguments in %s: -width=%d -height=%d -> %dx%d", name, argW, argH, width, height);
                return setenvOriginal(name, arguments.c_str(), overwrite);
            }
        }
    }
    return setenvOriginal(name, value, overwrite);
}
// One touch space for every engine and API. Touches arrive in window pixels;
// a game that was told the reduced size (by the native window, EGL, Vulkan's
// surface extent or a SurfaceView fixed to it) draws in that size and takes
// touches as if they were in it, so each one landed too far right and down.
// What the game draws at is observed (its full-window GL viewport, its Vulkan
// swapchain extent): at the reduced size, touches are scaled to it; at the
// window's own size (the rendering is mapped for it), they are left alone.
// Java views apply the scale at dispatch (NativeCore.getVirtualTouchScale),
// NativeActivity games through their AInputQueue events below.
std::atomic<float> touchScaleX{1.f}, touchScaleY{1.f};
static std::atomic<bool> touchSpaceKnown{false};
static bool nearSize(int value, int expected) { return std::abs(value - expected) <= std::max(2, expected / 100); }
void observeGameSpace(int gameW, int gameH, int reducedW, int reducedH, int sourceW, int sourceH, const char* api) {
    if (gameW <= 0 || gameH <= 0 || sourceW <= 0 || sourceH <= 0 || reducedW <= 0 || reducedH <= 0) return;
    float scaleX = 1.f, scaleY = 1.f;
    if (touchesInWindowPixels.load()) {
        // Touches stay in window pixels.
    } else if ((reducedW < sourceW || reducedH < sourceH) && nearSize(gameW, reducedW) && nearSize(gameH, reducedH)) {
        scaleX = float(gameW) / float(sourceW);
        scaleY = float(gameH) / float(sourceH);
    } else if (!nearSize(gameW, sourceW) || !nearSize(gameH, sourceH)) {
        return;  // A letterboxed or partial viewport says nothing about the touch space.
    }
    float oldX = touchScaleX.exchange(scaleX), oldY = touchScaleY.exchange(scaleY);
    if (!touchSpaceKnown.exchange(true) || std::fabs(oldX - scaleX) > 1e-4f || std::fabs(oldY - scaleY) > 1e-4f)
        DIAG("Touch space: %s %dx%d in a %dx%d window (reduced %dx%d): touches scaled %.4f x %.4f", api, gameW, gameH,
             sourceW, sourceH, reducedW, reducedH, scaleX, scaleY);
}
}  // namespace robian::screen
