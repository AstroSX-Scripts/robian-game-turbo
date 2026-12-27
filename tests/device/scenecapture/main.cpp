// SceneCapture on the phone's Vulkan driver: what it copies out of a game's frame
// against what the game drew, pixel by pixel. No window and no app. Run with
// tests/device/run.sh --suite=scenecapture.
#include "game.h"
#include "scenecapture/scenecapture.h"
#include "scenecapture/gles.h"
#include <dlfcn.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <functional>

namespace {
using namespace scenecapture_test;
namespace tap = robian::scene_capture;

int64_t nowNs() {
    timespec t{};
    clock_gettime(CLOCK_MONOTONIC, &t);
    return int64_t(t.tv_sec) * 1000000000LL + t.tv_nsec;
}
void* lockBuffer(AHardwareBuffer* buffer) {
    static void* library = dlopen("libnativewindow.so", RTLD_NOW);
    static const auto lock = reinterpret_cast<int (*)(AHardwareBuffer*, uint64_t, int32_t, const void*, void**)>(
        dlsym(library, "AHardwareBuffer_lock"));
    void* data = nullptr;
    return lock && lock(buffer, 2, -1, nullptr, &data) == 0 ? data : nullptr;
}
void unlockBuffer(AHardwareBuffer* buffer) {
    static void* library = dlopen("libnativewindow.so", RTLD_NOW);
    static const auto unlock =
        reinterpret_cast<int (*)(AHardwareBuffer*, int32_t*)>(dlsym(library, "AHardwareBuffer_unlock"));
    if (unlock) unlock(buffer, nullptr);
}

// The capture of frame |index| against what the game drew. Empty when right.
std::string compare(const tap::Frame& frame, int index) {
    const auto* data = static_cast<const unsigned char*>(lockBuffer(frame.buffer));
    if (!data) return "the buffer cannot be read";
    // Copies out first: reads of shared GPU memory are slow one by one.
    const std::vector<unsigned char> bytes(data, data + frame.bytes);
    unlockBuffer(frame.buffer);
    const auto scene = sceneOf(index, frame.width, frame.height);
    int wrongDepth = 0, wrongColor = 0;
    float worst = 0;
    for (int y = 0; y < frame.height; ++y)
        for (int x = 0; x < frame.width; ++x) {
            const size_t pixel = size_t(y) * size_t(frame.width) + size_t(x);
            const Rect want = at(scene, x, y, 0.f, kSky);
            float depth = 0, step = 0;
            if (frame.depth == tap::Depth::Unorm16) {
                uint16_t bits;
                std::memcpy(&bits, &bytes[frame.depthOffset + pixel * 2], 2);
                depth = float(bits) / 65535.f;
                step = 1.f / 65535.f;
            } else if (frame.depth == tap::Depth::Unorm24) {
                uint32_t bits;
                std::memcpy(&bits, &bytes[frame.depthOffset + pixel * 4], 4);
                depth = float(bits & 0xFFFFFFu) / 16777215.f;
                step = 1e-6f;
            } else
                std::memcpy(&depth, &bytes[frame.depthOffset + pixel * 4], 4);
            uint32_t color;
            std::memcpy(&color, &bytes[frame.colorOffset + pixel * 4], 4);
            worst = std::max(worst, std::fabs(depth - want.depth));
            if (std::fabs(depth - want.depth) > step) ++wrongDepth;
            if (color != want.rgba) ++wrongColor;
        }
    if (!wrongDepth && !wrongColor) return {};
    char text[160];
    std::snprintf(text, sizeof(text), "frame %d: %d pixels of wrong depth (worst %.5f), %d of wrong colour", index,
                  wrongDepth, worst, wrongColor);
    return text;
}

// Tells SceneCapture someone wants captures.
void ask() {
    tap::Frame frame;
    if (tap::acquire(0, frame)) tap::release(frame);
}

// A GLES 3.1 context on this thread, as the presenter has.
bool context(std::string& why) {
    static int state = 0;
    if (state) return state > 0;
    state = -1;
    fgtest::gl::Libraries libraries;
    if (!fgtest::gl::load(libraries, why)) return false;
    const EGLDisplay display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EGLConfig config;
    EGLint count = 0;
    const EGLint attributes[] = {EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT_KHR, EGL_SURFACE_TYPE, EGL_PBUFFER_BIT,
                                 EGL_NONE};
    const EGLint version[] = {EGL_CONTEXT_MAJOR_VERSION_KHR, 3, EGL_CONTEXT_MINOR_VERSION_KHR, 1, EGL_NONE};
    const EGLint size[] = {EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE};
    if (!eglInitialize(display, nullptr, nullptr) || !eglBindAPI(EGL_OPENGL_ES_API) ||
        !eglChooseConfig(display, attributes, &config, 1, &count) || !count) {
        why = "no EGL display";
        return false;
    }
    const EGLContext made = eglCreateContext(display, config, EGL_NO_CONTEXT, version);
    const EGLSurface surface = eglCreatePbufferSurface(display, config, size);
    if (!eglMakeCurrent(display, surface, surface, made)) {
        why = "no GLES 3.1 context";
        return false;
    }
    state = 1;
    return true;
}

// GLES reads the capture of frame |i| and compares it with the shown picture
// of that frame, and of one that shows something else.
bool readByGles(VkFormat format, std::string& why) {
    constexpr int kWidth = 1320, kHeight = 600;
    if (!context(why)) return false;
    Game game;
    if (!game.start(kWidth, kHeight, format, true, why)) return false;
    ask();
    GLuint textures[2] = {};
    glGenTextures(2, textures);
    tap::Frame frame;
    for (const int i : {0, 60, 61}) {
        if (i == 61) tap::release(frame);
        if (!game.frame(i, Game::Whole, why)) return false;
        const int64_t queued = nowNs();
        const auto& pixels = game.screen();
        const bool got = tap::acquire(queued, frame);
        if (!i) continue;
        if (!got) {
            why = "no capture";
            return false;
        }
        glBindTexture(GL_TEXTURE_2D, textures[i - 60]);
        glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, kWidth, kHeight);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, kWidth, kHeight, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
    }
    // Truth on the probe's own grid.
    const auto scene = sceneOf(61, kWidth, kHeight), hud = hudOf(61, kWidth, kHeight);
    int outside = 0, sky = 0;
    float highest = 0;
    for (int i = 0; i < 64 * 36; ++i) {
        const int x = (i % 64 * 2 + 1) * kWidth / 128, y = (i / 64 * 2 + 1) * kHeight / 72;
        const Rect under = at(scene, x, y, 0, kSky);
        if (at(hud, x, y, 0, under.rgba).rgba == under.rgba) ++outside;
        if (under.depth <= 0) ++sky;
        highest = std::max(highest, under.depth);
    }
    tap::GlReader reader;
    tap::Probe own, other;
    const bool ok = reader.probe(frame, textures[1], own) && reader.probe(frame, textures[0], other);
    reader.release();
    tap::release(frame);
    glDeleteTextures(2, textures);
    if (!ok) {
        why = "GLES cannot read the buffer";
        return false;
    }
    const float samples = 64.f * 36.f;
    char text[200];
    std::snprintf(
        text, sizeof(text),
        "%.1f%% as shown (HUD aside %.1f%%), %.1f%% of the previous frame; depth to %.4f (%.4f), sky %.1f%% (%.1f%%)",
        100.f * own.same, 100.f * float(outside) / samples, 100.f * other.same, own.highest, highest,
        100.f * own.cleared, 100.f * float(sky) / samples);
    why = text;
    return std::fabs(own.same - float(outside) / samples) < 0.001f && other.same < own.same - 0.005f &&
           own.lowest == 0 && std::fabs(own.highest - highest) < 1e-4f &&
           std::fabs(own.cleared - float(sky) / samples) < 0.001f;
}

struct Check {
    const char* name;
    std::function<bool(std::string&)> run;  // fills the reason on failure
};

bool captures(int width, int height, VkFormat format, std::string& why) {
    Game game;
    if (!game.start(width, height, format, true, why)) return false;
    if (!game.supported(format)) {
        why = "the GPU has no such depth format: skipped";
        return true;
    }
    tap::takeStats();
    int matched = 0;
    constexpr int kFrames = 12;
    for (int i = 0; i < kFrames; ++i) {
        if (!game.frame(i, Game::Whole, why)) return false;
        const int64_t queued = nowNs();
        game.finish(i);
        tap::Frame frame;
        if (!tap::acquire(queued, frame)) {
            if (i == 0) continue;  // the first frame only shows which image goes to the screen
            why = "frame " + std::to_string(i) + " has no capture";
            return false;
        }
        why = compare(frame, i);
        tap::release(frame);
        if (!why.empty()) return false;
        ++matched;
    }
    why = std::to_string(matched) + " frames, every pixel right";
    return matched == kFrames - 1;
}
}  // namespace

int main(int argc, char** argv) {
    std::string only;
    bool list = false;
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--list"))
            list = true;
        else if (!std::strncmp(argv[i], "--only=", 7))
            only = argv[i] + 7;
        else if (!std::strncmp(argv[i], "--save=", 7))
            continue;  // run.sh gives it to every suite
        else if (!std::strcmp(argv[i], "--help")) {
            std::printf("scenecapture_device_test [--list] [--only=part]\n");
            return 0;
        }
    }
    tap::configure(true);

    const std::vector<Check> checks = {
        {"scenecapture.depth_d32s8",
         [](std::string& why) { return captures(1320, 600, VK_FORMAT_D32_SFLOAT_S8_UINT, why); }},
        {"scenecapture.depth_d24s8",
         [](std::string& why) { return captures(1280, 720, VK_FORMAT_D24_UNORM_S8_UINT, why); }},
        {"scenecapture.depth_d16_odd_size",
         [](std::string& why) { return captures(1067, 601, VK_FORMAT_D16_UNORM, why); }},
        {"scenecapture.which_side_is_far",
         [](std::string& why) {
             for (const float farthest : {0.f, 1.f}) {
                 Game game;
                 if (!game.start(640, 360, VK_FORMAT_D32_SFLOAT_S8_UINT, true, why)) return false;
                 game.farthest = farthest;
                 tap::Frame frame;
                 for (int i = 0; i < 3; ++i) {
                     if (!game.frame(i, Game::Whole, why)) return false;
                     const int64_t queued = nowNs();
                     game.finish(i);
                     if (!tap::acquire(queued, frame)) continue;
                     tap::release(frame);
                     if (frame.farthest != farthest) {
                         why =
                             "cleared to " + std::to_string(farthest) + ", reported " + std::to_string(frame.farthest);
                         return false;
                     }
                 }
                 if (!frame.buffer) {
                     why = "no capture";
                     return false;
                 }
             }
             return true;
         }},
        {"scenecapture.frames_in_flight",
         [](std::string& why) {
             // Frames are taken two late, as the presenter does; one in four is never taken.
             Game game;
             if (!game.start(640, 360, VK_FORMAT_D32_SFLOAT_S8_UINT, true, why)) return false;
             ask();
             std::vector<int64_t> queued;
             int matched = 0;
             for (int i = 0; i < 40; ++i) {
                 if (!game.frame(i, Game::Whole, why)) return false;
                 queued.push_back(nowNs());
                 const int take = i - 2;
                 if (take < 1 || take % 4 == 3) continue;
                 game.finish(take);
                 tap::Frame frame;
                 if (!tap::acquire(queued[size_t(take)], frame)) {
                     why = "frame " + std::to_string(take) + " has no capture";
                     return false;
                 }
                 why = compare(frame, take);
                 tap::release(frame);
                 if (!why.empty()) return false;
                 ++matched;
             }
             why = std::to_string(matched) + " frames matched to their own capture";
             return matched == 28;
         }},
        {"scenecapture.menu_frames_have_none",
         [](std::string& why) {
             Game game;
             if (!game.start(640, 360, VK_FORMAT_D32_SFLOAT_S8_UINT, true, why)) return false;
             for (int i = 0; i < 9; ++i) {
                 const bool menu = i % 3 == 2;
                 if (!game.frame(i, menu ? Game::Menu : Game::Whole, why)) return false;
                 const int64_t queued = nowNs();
                 game.finish(i);
                 tap::Frame frame;
                 const bool got = tap::acquire(queued, frame);
                 tap::release(frame);
                 if (got != (i > 0 && !menu)) {
                     why = "frame " + std::to_string(i) + (got ? " (menu) has a capture" : " has no capture");
                     return false;
                 }
             }
             return true;
         }},
        {"scenecapture.gles_reads_d32", [](std::string& why) { return readByGles(VK_FORMAT_D32_SFLOAT_S8_UINT, why); }},
        {"scenecapture.gles_reads_d24", [](std::string& why) { return readByGles(VK_FORMAT_D24_UNORM_S8_UINT, why); }},
        {"scenecapture.gles_reads_d16", [](std::string& why) { return readByGles(VK_FORMAT_D16_UNORM, why); }},
        {"scenecapture.split_frames_have_none",
         [](std::string& why) {
             Game game;
             if (!game.start(640, 360, VK_FORMAT_D32_SFLOAT_S8_UINT, true, why)) return false;
             ask();
             tap::takeStats();
             for (int i = 0; i < 9; ++i)
                 if (!game.frame(i, i % 3 == 2 ? Game::Split : Game::Whole, why)) return false;
             const tap::Stats stats = tap::takeStats();
             why = std::to_string(stats.captured) + " captured, " + std::to_string(stats.apart) + " reported apart";
             return stats.captured == 5 && stats.apart == 3;
         }},
        {"scenecapture.no_buffer_lost",
         [](std::string& why) {
             // New swapchains with a frame recorded and never shown, or cut short.
             Game game;
             if (!game.start(640, 360, VK_FORMAT_D32_SFLOAT_S8_UINT, true, why)) return false;
             for (int i = 0; i < 24; ++i) {
                 for (const Game::Kind kind : {Game::Whole, Game::Whole, i % 2 ? Game::Uncopied : Game::Unpresented}) {
                     ask();
                     if (!game.frame(i, kind, why)) return false;
                 }
                 if (!game.recreate(why)) return false;
             }
             ask();
             tap::takeStats();
             for (int i = 0; i < 4; ++i)
                 if (!game.frame(i, Game::Whole, why)) return false;
             const tap::Stats stats = tap::takeStats();
             why = std::to_string(stats.captured) + " of 4 captured after 24 new swapchains, " +
                   std::to_string(stats.noSlot) + " without a buffer, " + std::to_string(stats.apart) + " apart";
             return stats.captured == 3 && stats.noSlot == 0;
         }},
        {"scenecapture.stops_without_reader",
         [](std::string& why) {
             Game game;
             if (!game.start(640, 360, VK_FORMAT_D32_SFLOAT_S8_UINT, true, why)) return false;
             ask();
             tap::takeStats();
             for (int i = 0; i < 60; ++i)
                 if (!game.frame(i, Game::Whole, why)) return false;
             const tap::Stats stats = tap::takeStats();
             why = std::to_string(stats.captured) + " of " + std::to_string(stats.presented) + " captured, " +
                   std::to_string(stats.noSlot) + " without a buffer";
             return stats.presented == 60 && stats.captured > 20 && stats.captured < 40 && stats.noSlot == 0;
         }},
        {"scenecapture.game_picture_unchanged",
         [](std::string& why) {
             std::vector<uint32_t> pictures[2];
             for (int tapped = 0; tapped < 2; ++tapped) {
                 Game game;
                 if (!game.start(1320, 600, VK_FORMAT_D32_SFLOAT_S8_UINT, tapped, why)) return false;
                 ask();
                 tap::takeStats();
                 for (int i = 0; i < 6; ++i)
                     if (!game.frame(i, Game::Whole, why)) return false;
                 if (tapped && tap::takeStats().captured != 5) {
                     why = "nothing was captured";
                     return false;
                 }
                 pictures[tapped] = game.screen();
             }
             const auto scene = sceneOf(5, 1320, 600), hud = hudOf(5, 1320, 600);
             int wrong = 0;
             for (int i = 0; i < 1320 * 600; ++i) {
                 const Rect under = at(scene, i % 1320, i / 1320, 0, kSky);
                 if (pictures[1][size_t(i)] != at(hud, i % 1320, i / 1320, 0, under.rgba).rgba) ++wrong;
             }
             why = std::to_string(wrong) + " wrong pixels" +
                   (pictures[0] == pictures[1] ? "" : ", differs from the game without the capture");
             return wrong == 0 && pictures[0] == pictures[1];
         }},
        {"scenecapture.gpu_cost",
         [](std::string& why) {
             char text[200] = {};
             bool fine = true;
             for (const auto& size : {std::pair<int, int>{1320, 600}, {2400, 1080}}) {
                 double ms[2] = {};
                 for (int tapped = 0; tapped < 2; ++tapped) {
                     Game game;
                     if (!game.start(size.first, size.second, VK_FORMAT_D32_SFLOAT_S8_UINT, tapped, why)) return false;
                     std::vector<double> times;
                     tap::takeStats();
                     for (int i = 0; i < 120; ++i) {
                         ask();
                         if (!game.frame(i, Game::Whole, why)) return false;
                         const double took = game.finish(i);
                         if (i >= 40) times.push_back(took);
                     }
                     if (tapped && tap::takeStats().captured != 119) {
                         why = "not every frame was captured";
                         return false;
                     }
                     std::nth_element(times.begin(), times.begin() + 40, times.end());
                     ms[tapped] = times[40];
                 }
                 std::snprintf(text + std::strlen(text), sizeof(text) - std::strlen(text),
                               "%s%dx%d: %.2f ms more (%.2f against %.2f)", *text ? "; " : "", size.first, size.second,
                               ms[1] - ms[0], ms[1], ms[0]);
                 fine = fine && ms[1] - ms[0] < 3.0;
             }
             why = text;
             return fine;
         }},
    };
    int failed = 0, ran = 0;
    for (const Check& check : checks) {
        if (!only.empty() && std::string(check.name).find(only) == std::string::npos) continue;
        if (list) {
            std::printf("%s\n", check.name);
            continue;
        }
        std::string why;
        const bool ok = check.run(why);
        ++ran;
        if (!ok) ++failed;
        std::printf("[%s] %s%s%s\n", ok ? "  OK  " : " FAIL ", check.name, why.empty() ? "" : "  ", why.c_str());
        std::fflush(stdout);
    }
    if (!list) std::printf("%d of %d passed\n", ran - failed, ran);
    return failed ? 1 : 0;
}
