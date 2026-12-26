// Fingers put on the window, and the place in its picture where the game takes each to be.
#include "render.h"
#include "../../../engine/engine.h"
#include <android/configuration.h>
#include <android/input.h>
#include <dlfcn.h>
#include <cmath>
#include <cstdio>

namespace render {
namespace {
constexpr int kDisplayDensity = 480, kChosenDensity = 320;

bool close(float a, float b) { return std::abs(a - b) < .01f; }

std::string place(float x, float y) {
    char text[40];
    std::snprintf(text, sizeof text, "%.2f,%.2f", x, y);
    return text;
}
}  // namespace

const std::vector<Finger>& fingers() {
    static const std::vector<Finger> all{{.1f, .9f, .15f, .8f}, {.9f, .9f, .8f, .7f}, {.6f, .1f, .95f, .05f}};
    return all;
}

void useDensity(int width, int windowWidth) {
    robian::engine::setDisplayDensity(kDisplayDensity * width / windowWidth, true);
}

std::string misplaced(AInputQueue* queue, int layoutWidth, int layoutHeight) {
    std::string wrong;
    auto compare = [&](const char* what, float gotX, float gotY, float x, float y) {
        gotX /= float(layoutWidth);
        gotY /= float(layoutHeight);
        if (wrong.empty() && (!close(gotX, x) || !close(gotY, y)))
            wrong = std::string("a finger at ") + place(x, y) + " of the window lands at " + place(gotX, gotY) +
                    " of the game's controls (" + what + ")";
    };
    AInputEvent* event = nullptr;
    size_t moves = 0, sticks = 0;
    while (AInputQueue_getEvent(queue, &event) >= 0) {
        if (AInputEvent_getSource(event) == AINPUT_SOURCE_JOYSTICK) {
            ++sticks;
            const float x = AMotionEvent_getAxisValue(event, AMOTION_EVENT_AXIS_X, 0);
            const float y = AMotionEvent_getY(event, 0);
            if (wrong.empty() && (!close(x, .5f) || !close(y, -1)))
                wrong = "a joystick at " + place(.5f, -1) + " reads " + place(x, y);
        } else if (moves < fingers().size()) {
            // Both fingers of a stick and a camera; each moved once since the last event.
            const Finger& first = fingers()[moves];
            const Finger& second = fingers()[++moves % fingers().size()];
            const Finger* both[] = {&first, &second};
            if (AMotionEvent_getPointerCount(event) != 2 || AMotionEvent_getHistorySize(event) != 1)
                return "a touch arrived without its second finger or its history";
            for (size_t i = 0; i < 2; ++i) {
                const Finger& f = *both[i];
                compare("getX", AMotionEvent_getX(event, i), AMotionEvent_getY(event, i), f.x, f.y);
                compare("getRawX", AMotionEvent_getRawX(event, i), AMotionEvent_getRawY(event, i), f.x, f.y);
                compare("getAxisValue", AMotionEvent_getAxisValue(event, AMOTION_EVENT_AXIS_X, i),
                        AMotionEvent_getAxisValue(event, AMOTION_EVENT_AXIS_Y, i), f.x, f.y);
                compare("getHistoricalX", AMotionEvent_getHistoricalX(event, i, 0),
                        AMotionEvent_getHistoricalY(event, i, 0), f.fromX, f.fromY);
                compare("getHistoricalRawX", AMotionEvent_getHistoricalRawX(event, i, 0),
                        AMotionEvent_getHistoricalRawY(event, i, 0), f.fromX, f.fromY);
                compare("getHistoricalAxisValue",
                        AMotionEvent_getHistoricalAxisValue(event, AMOTION_EVENT_AXIS_X, i, 0),
                        AMotionEvent_getHistoricalAxisValue(event, AMOTION_EVENT_AXIS_Y, i, 0), f.fromX, f.fromY);
            }
        }
        AInputQueue_finishEvent(queue, event, 1);
    }
    if (moves != fingers().size() || sticks != 1)
        return "only " + std::to_string(moves + sticks) + " of " + std::to_string(fingers().size() + 1) +
               " events arrived";
    return wrong;
}

std::string wrongDensity(int layoutWidth, int windowWidth) {
    AConfiguration* configuration = AConfiguration_new();
    AConfiguration_setDensity(configuration, kDisplayDensity);
    const int got = AConfiguration_getDensity(configuration), want = kDisplayDensity * layoutWidth / windowWidth;
    robian::engine::setDisplayDensity(kChosenDensity, false);
    const int chosen = AConfiguration_getDensity(configuration);
    AConfiguration_delete(configuration);
    if (got != want)
        return "controls laid out in " + std::to_string(layoutWidth) + " of " + std::to_string(windowWidth) +
               " pixels at " + std::to_string(got) + " dpi instead of " + std::to_string(want);
    if (chosen != kChosenDensity) return "a chosen density of 320 reads " + std::to_string(chosen);
    return "";
}

AInputQueue* inputQueue(JNIEnv* env, jobject queue) {
    // Android 13.
    auto fromJava = reinterpret_cast<AInputQueue* (*)(JNIEnv*, jobject)>(dlsym(RTLD_DEFAULT, "AInputQueue_fromJava"));
    return fromJava ? fromJava(env, queue) : nullptr;
}
}  // namespace render
