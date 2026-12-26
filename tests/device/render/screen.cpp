// The scene, and the ImageReader that stands in for the display.
#include "render.h"
#include <media/NdkImageReader.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <utility>

namespace render {
Stripes stripes = Stripes::None;

std::vector<Rect> scene(int frame) {
    std::vector<Rect> all{{0, 0, .5f, .5f, kQuarters[0]},
                          {.5f, 0, 1, .5f, kQuarters[1]},
                          {0, .5f, .5f, 1, kQuarters[2]},
                          {.5f, .5f, 1, 1, kQuarters[3]}};
    for (int i = 0; i < 40; ++i)
        all.push_back({.40f, .30f + i * .002f, .44f + i * .003f, .302f + i * .002f, {0, 0, 0}});
    if (stripes != Stripes::None)
        for (int i = 0; i < 26; ++i) {
            const float left = std::fmod(float(i) * .0385f + float(i * i % 7) * .0025f +
                                             (stripes == Stripes::Moving ? float(frame) * .006f : 0.f),
                                         1.f);
            const float right = std::min(1.f, left + .008f + float(i * 5 % 3) * .004f);
            for (auto [top, bottom] : {std::pair{.07f, .17f}, {.23f, .42f}, {.83f, .93f}})
                all.push_back({left, top, right, bottom, {0, 0, 0}});
        }
    const float x = .30f + float(frame % 40) * .01f;
    all.push_back({x, .44f, x + .03f, .56f, {0, 0, 0}});
    return all;
}

std::vector<Vertex> triangles(int frame) {
    std::vector<Vertex> out;
    for (const Rect& rect : scene(frame)) {
        const float r = rect.color.r / 255.f, g = rect.color.g / 255.f, b = rect.color.b / 255.f;
        const float x0 = rect.x0 * 2 - 1, x1 = rect.x1 * 2 - 1, y0 = 1 - rect.y0 * 2, y1 = 1 - rect.y1 * 2;
        for (auto [x, y] : {std::pair{x0, y0}, {x1, y0}, {x0, y1}, {x1, y0}, {x1, y1}, {x0, y1}})
            out.push_back({x, y, r, g, b});
    }
    return out;
}

static void arrived(void* screen, AImageReader* reader) { static_cast<Screen*>(screen)->look(reader); }

Screen::Screen(int width, int height) {
    AImageReader* reader = nullptr;
    AImageReader_newWithUsage(width, height, AIMAGE_FORMAT_RGBA_8888,
                              AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN | AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE, 5,
                              &reader);
    if (!reader) return;
    reader_ = reader;
    AImageReader_ImageListener listener{this, arrived};
    AImageReader_setImageListener(reader, &listener);
    AImageReader_getWindow(reader, &window_);
}

// An ImageReader's window cannot be resized: its answers are swapped instead, in the
// platform's ANativeWindow (system/window.h), whose layout is the same on every version.
namespace {
struct PlatformWindow {
    int magic, version;
    void* reserved[4];
    void (*reference[2])(void*);
    uint32_t flags;
    int minSwapInterval, maxSwapInterval;
    float xdpi, ydpi;
    intptr_t oem[4];
    int (*setSwapInterval)(ANativeWindow*, int);
    void* deprecated[3];
    int (*query)(const ANativeWindow*, int, int*);
};
int (*queryOriginal)(const ANativeWindow*, int, int*) = nullptr;
std::atomic<bool> turnedNow{false};
int turnedQuery(const ANativeWindow* window, int what, int* value) {
    // NATIVE_WINDOW_WIDTH and HEIGHT, then their DEFAULT_ ones.
    if (turnedNow && (what == 0 || what == 1 || what == 6 || what == 7)) what ^= 1;
    return queryOriginal(window, what, value);
}
}  // namespace
void Screen::turn(bool turned) {
    auto* platform = reinterpret_cast<PlatformWindow*>(window_);
    if (!queryOriginal) {
        queryOriginal = platform->query;
        platform->query = turnedQuery;
    }
    turnedNow = turned;
}

Screen::~Screen() {
    if (reader_) AImageReader_delete(static_cast<AImageReader*>(reader_));
}

void Screen::look(void* reader) {
    AImage* image = nullptr;
    if (AImageReader_acquireNextImage(static_cast<AImageReader*>(reader), &image) != AMEDIA_OK || !image) return;
    int32_t width = 0, height = 0, stride = 0;
    uint8_t* pixels = nullptr;
    int size = 0;
    AImageCropRect crop{};
    AImage_getWidth(image, &width);
    AImage_getHeight(image, &height);
    AImage_getPlaneRowStride(image, 0, &stride);
    const bool readable = AImage_getPlaneData(image, 0, &pixels, &size) == AMEDIA_OK && pixels;
    AImage_getCropRect(image, &crop);
    if (crop.right > crop.left && crop.bottom > crop.top) {
        width = crop.right - crop.left;
        height = crop.bottom - crop.top;
    }
    auto at = [&](float x, float y) {
        const uint8_t* p = pixels + int(y * height) * stride + int(x * width) * 4;
        return Color{p[0], p[1], p[2]};
    };
    auto near = [](Color a, Color b, int by) {
        return std::abs(a.r - b.r) <= by && std::abs(a.g - b.g) <= by && std::abs(a.b - b.b) <= by;
    };
    auto wanted = [&](Color c) { return expected ? expected(c) : c; };
    std::string wrong;
    int soft = 0;
    Color patch{};
    if (!readable) {
        wrong = "its pixels cannot be read";
    } else {
        // Corners and centers of each quarter: a cropped, shifted, turned or mirrored picture fails one.
        const float spots[] = {.03f, .25f, .47f, .53f, .75f, .97f};
        for (float y : {.04f, .20f, .80f, .96f})
            for (float x : spots) {
                const Color got = at(x, y), want = wanted(kQuarters[(y > .5f) * 2 + (x > .5f)]);
                if (wrong.empty() && !near(got, want, 14)) {
                    char text[160];
                    std::snprintf(text, sizeof text, "%dx%d, at %.2f,%.2f: %d,%d,%d instead of %d,%d,%d", width, height,
                                  x, y, got.r, got.g, got.b, want.r, want.g, want.b);
                    wrong = text;
                }
            }
        // Slow to look at every pixel: one frame in four.
        if (report().frames % 4 == 0)
            for (int y = int(.28f * height); y < int(.58f * height); ++y)
                for (int x = int(.2f * width); x < int(.8f * width); ++x) {
                    const Color c = at((x + .5f) / width, (y + .5f) / height);
                    bool known = near(c, wanted({0, 0, 0}), 20);
                    for (const Color& quarter : kQuarters) known = known || near(c, wanted(quarter), 20);
                    soft += !known;
                }
        patch = at(.5f, .70f);
    }
    AImage_delete(image);
    std::lock_guard<std::mutex> lock(mutex_);
    ++report_.frames;
    report_.width = width;
    report_.height = height;
    report_.soft = std::max(report_.soft, soft);
    report_.patch = patch;
    if (!wrong.empty()) report_.lastWrong = report_.frames;
    if (!wrong.empty() && !report_.wrong++) report_.first = "frame " + std::to_string(report_.frames) + " " + wrong;
}

Screen::Report Screen::report() {
    std::lock_guard<std::mutex> lock(mutex_);
    return report_;
}
}  // namespace render
