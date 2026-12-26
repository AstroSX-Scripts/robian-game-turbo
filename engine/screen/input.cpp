// Touch coordinates scaled from the reduced window back to the screen.
#include "internal.h"

namespace robian::screen {
// NativeActivity input: coordinates of the events the game takes from its
// AInputQueue are scaled when read. Other events (AMotionEvent_fromJava of a
// Java view's touch, already scaled at dispatch) are not.
static std::mutex queueEventsMutex;
static std::vector<const AInputEvent*> queueEvents;
static bool fromQueue(const AInputEvent* event) {
    std::lock_guard<std::mutex> lock(queueEventsMutex);
    return std::find(queueEvents.begin(), queueEvents.end(), event) != queueEvents.end();
}
static bool scalesQueueEvent(const AInputEvent* event) {
    // A joystick's x and y are its stick, not a place in the window.
    return (touchScaleX.load() != 1.f || touchScaleY.load() != 1.f) && event && fromQueue(event) &&
           (AInputEvent_getSource(event) & AINPUT_SOURCE_CLASS_MASK) == AINPUT_SOURCE_CLASS_POINTER;
}
decltype(&AMotionEvent_getX) motionX = nullptr;
decltype(&AMotionEvent_getY) motionY = nullptr;
decltype(&AMotionEvent_getRawX) motionRawX = nullptr;
decltype(&AMotionEvent_getRawY) motionRawY = nullptr;
decltype(&AMotionEvent_getHistoricalX) motionHistoricalX = nullptr;
decltype(&AMotionEvent_getHistoricalY) motionHistoricalY = nullptr;
decltype(&AMotionEvent_getHistoricalRawX) motionHistoricalRawX = nullptr;
decltype(&AMotionEvent_getHistoricalRawY) motionHistoricalRawY = nullptr;
static float scaledX(const AInputEvent* event, float value) {
    return scalesQueueEvent(event) ? value * touchScaleX.load() : value;
}
static float scaledY(const AInputEvent* event, float value) {
    return scalesQueueEvent(event) ? value * touchScaleY.load() : value;
}
float gotMotionX(const AInputEvent* e, size_t i) { return scaledX(e, motionX(e, i)); }
float gotMotionY(const AInputEvent* e, size_t i) { return scaledY(e, motionY(e, i)); }
float gotMotionRawX(const AInputEvent* e, size_t i) { return scaledX(e, motionRawX(e, i)); }
float gotMotionRawY(const AInputEvent* e, size_t i) { return scaledY(e, motionRawY(e, i)); }
float gotHistoricalX(const AInputEvent* e, size_t i, size_t h) { return scaledX(e, motionHistoricalX(e, i, h)); }
float gotHistoricalY(const AInputEvent* e, size_t i, size_t h) { return scaledY(e, motionHistoricalY(e, i, h)); }
float gotHistoricalRawX(const AInputEvent* e, size_t i, size_t h) { return scaledX(e, motionHistoricalRawX(e, i, h)); }
float gotHistoricalRawY(const AInputEvent* e, size_t i, size_t h) { return scaledY(e, motionHistoricalRawY(e, i, h)); }
decltype(&AMotionEvent_getAxisValue) motionAxisValue = nullptr;
decltype(&AMotionEvent_getHistoricalAxisValue) motionHistoricalAxisValue = nullptr;
static float scaledAxis(const AInputEvent* event, int32_t axis, float value) {
    if (axis == AMOTION_EVENT_AXIS_X) return scaledX(event, value);
    return axis == AMOTION_EVENT_AXIS_Y ? scaledY(event, value) : value;
}
float gotAxisValue(const AInputEvent* e, int32_t axis, size_t i) {
    return scaledAxis(e, axis, motionAxisValue(e, axis, i));
}
float gotHistoricalAxisValue(const AInputEvent* e, int32_t axis, size_t i, size_t h) {
    return scaledAxis(e, axis, motionHistoricalAxisValue(e, axis, i, h));
}
decltype(&AInputQueue_finishEvent) inputQueueFinishEvent = nullptr;
void finishedInputEvent(AInputQueue* queue, AInputEvent* event, int handled) {
    {
        std::lock_guard<std::mutex> lock(queueEventsMutex);
        queueEvents.erase(std::remove(queueEvents.begin(), queueEvents.end(), event), queueEvents.end());
    }
    inputQueueFinishEvent(queue, event, handled);
}
// Native touch input: NativeActivity games read touches from an AInputQueue.
decltype(&AInputQueue_getEvent) inputQueueGetEvent = nullptr;
static std::atomic<bool> loggedNativeInput{false};
int32_t gotInputEvent(AInputQueue* queue, AInputEvent** event) {
    int32_t result = inputQueueGetEvent(queue, event);
    if (result >= 0 && event && *event && AInputEvent_getType(*event) == AINPUT_EVENT_TYPE_MOTION) {
        std::lock_guard<std::mutex> lock(queueEventsMutex);
        // Events are finished in order; a game that never finishes one must not grow this.
        if (queueEvents.size() >= 64) queueEvents.erase(queueEvents.begin());
        queueEvents.push_back(*event);
    }
    if (result >= 0 && event && *event && AInputEvent_getType(*event) == AINPUT_EVENT_TYPE_MOTION &&
        (AMotionEvent_getAction(*event) & AMOTION_EVENT_ACTION_MASK) == AMOTION_EVENT_ACTION_DOWN &&
        !loggedNativeInput.exchange(true)) {
        DIAG("Input path: native AInputQueue (NativeActivity) first touch=%.0f,%.0f raw=%.0f,%.0f engine=%s",
             AMotionEvent_getX(*event, 0), AMotionEvent_getY(*event, 0), AMotionEvent_getRawX(*event, 0),
             AMotionEvent_getRawY(*event, 0), engineName());
    }
    return result;
}
}  // namespace robian::screen
