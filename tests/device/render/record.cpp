// A game recorded as screen recorders do it: its window is a layer that Android composes on a virtual display, whose
// surface is the recorder's. Nothing is shown on the phone's screen, and nothing of it is recorded.
#include "render.h"
#include "../../../engine/engine.h"
#include <android/native_window_jni.h>
#include <media/NdkImageReader.h>
#include <jni.h>
#include <time.h>
#include <unistd.h>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <mutex>
#include <string>
#include <vector>

namespace {
using namespace render;
constexpr int kWidth = 1280, kHeight = 720;

double seconds() {
    timespec t{};
    clock_gettime(CLOCK_MONOTONIC, &t);
    return double(t.tv_sec) + t.tv_nsec / 1e9;
}

// Where the scene's moving bar is in every recorded frame, in pixels.
struct Recorder {
    AImageReader* reader = nullptr;
    ANativeWindow* window = nullptr;
    std::mutex mutex;
    std::vector<int> bars;

    Recorder() {
        AImageReader_newWithUsage(kWidth, kHeight, AIMAGE_FORMAT_RGBA_8888,
                                  AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN | AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE, 5,
                                  &reader);
        if (!reader) return;
        AImageReader_ImageListener listener{this,
                                            [](void* self, AImageReader*) { static_cast<Recorder*>(self)->take(); }};
        AImageReader_setImageListener(reader, &listener);
        AImageReader_getWindow(reader, &window);
    }
    void take() {
        AImage* image = nullptr;
        if (AImageReader_acquireNextImage(reader, &image) != AMEDIA_OK || !image) return;
        uint8_t* pixels = nullptr;
        int size = 0, stride = 0, bar = -1;
        AImage_getPlaneRowStride(image, 0, &stride);
        if (AImage_getPlaneData(image, 0, &pixels, &size) == AMEDIA_OK && pixels) {
            const uint8_t* row = pixels + int(.54f * kHeight) * stride;
            for (int x = int(.25f * kWidth); bar < 0 && x < int(.8f * kWidth); ++x)
                if (row[x * 4] + row[x * 4 + 1] + row[x * 4 + 2] < 60) bar = x;
        }
        AImage_delete(image);
        std::lock_guard<std::mutex> lock(mutex);
        bars.push_back(bar);
    }
};
Recorder* recorder = nullptr;
std::string path;
}  // namespace

extern "C" {
JNIEXPORT jobject JNICALL Java_RecordTest_recorder(JNIEnv* env, jclass, jstring profile) {
    const char* chars = env->GetStringUTFChars(profile, nullptr);
    const std::string text = std::string(chars) + "\nVIRTUAL_FPS_OVERLAY=true\n";
    env->ReleaseStringUTFChars(profile, chars);
    const char* folder = std::getenv("RENDER_TEST_DIR");
    path = (folder ? folder : "/data/local/tmp") + std::string("/record-") + std::to_string(getpid());
    std::ofstream(path) << text;
    namespace engine = robian::engine;
    engine::loadGraphicsLibraries();
    engine::applyLaunchText(text);
    engine::setDisplayMaxRefreshRate(120.f);
    engine::setWindowSize(kWidth, kHeight);
    engine::setScreen(0, 0, 0);
    engine::applyConfigText(text);
    engine::setLiveConfigPath(path);
    recorder = new Recorder;
    return recorder->window ? ANativeWindow_toSurface(env, recorder->window) : nullptr;
}

// Plays the game on |surface| and prints what the recorder got.
JNIEXPORT jint JNICALL Java_RecordTest_play(JNIEnv* env, jclass, jobject surface, jstring name, jboolean generates) {
    const char* chars = env->GetStringUTFChars(name, nullptr);
    std::unique_ptr<Game> game = !std::strncmp(chars, "vulkan", 6) ? vulkanGame(false) : glesGame(3, 0);
    game->displayWidth = kWidth;
    game->displayHeight = kHeight;
    bool good = game->start(ANativeWindow_fromSurface(env, surface));
    int frame = 0;
    auto play = [&](double time) {
        for (const double end = seconds() + time; good && seconds() < end; ++frame) {
            good = game->draw(frame);
            usleep(24000);
        }
    };
    play(1.5);
    size_t from;
    {
        std::lock_guard<std::mutex> lock(recorder->mutex);
        from = recorder->bars.size();
    }
    const int first = frame;
    const double began = seconds();
    play(4);
    const double spent = seconds() - began;
    std::vector<int> bars;
    {
        std::lock_guard<std::mutex> lock(recorder->mutex);
        bars.assign(recorder->bars.begin() + long(from), recorder->bars.end());
    }
    int native = -1, generated = -1;
    std::ifstream(path + ".fps." + std::to_string(getpid())) >> native >> generated;
    // The game's own frames have the bar on one of 40 places; the generated ones between them.
    int pictures = 0, between = 0, lost = 0, seen = 0;
    for (size_t i = 0; i < bars.size(); ++i) {
        if (bars[i] < 0) {
            // Where the scene starts over, the bar jumps back and the pictures between the two may have none.
            size_t next = i;
            while (next < bars.size() && bars[next] < 0) ++next;
            const bool startsOver = !seen || next == bars.size() || bars[next] < seen;
            lost += !startsOver || next - i > 3;
            continue;
        }
        const bool same = bars[i] == seen;
        seen = bars[i];
        if (same) continue;
        ++pictures;
        const float place = (float(bars[i]) / kWidth - .30f) / .01f;
        between += std::abs(place - std::round(place)) > .2f;
    }
    const double own = (frame - first) / spent;
    const bool right =
        good && !lost && pictures / spent > own * .8 && (generates ? between / spent > own * .5 : between < 5);
    std::printf(
        "record/%-22s %s game %.0f fps, generated %d; recorded %.0f frames a second, %.0f different "
        "pictures, %.0f of them generated%s%s\n",
        chars, right ? "[  OK  ]" : "[ FAIL ]", own, generated, bars.size() / spent, pictures / spent, between / spent,
        lost ? (", " + std::to_string(lost) + " without the game").c_str() : "",
        good ? "" : (", " + game->error).c_str());
    std::fflush(stdout);
    env->ReleaseStringUTFChars(name, chars);
    std::remove(path.c_str());
    std::remove((path + ".fps." + std::to_string(getpid())).c_str());
    return right ? 0 : 1;
}
}
