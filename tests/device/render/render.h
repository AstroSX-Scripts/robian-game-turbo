// What the render suite's games draw, and the window that checks each frame they show.
#pragma once
#include <android/input.h>
#include <android/native_window.h>
#include <jni.h>
#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace render {

struct Color {
    int r, g, b;
};
// Quarters of the screen: top left, top right, bottom left, bottom right.
constexpr Color kQuarters[4] = {{220, 40, 40}, {40, 200, 60}, {40, 80, 220}, {230, 230, 230}};

// In 0..1 of the screen, y down. Drawn in order.
struct Rect {
    float x0, y0, x1, y1;
    Color color;
};
struct Vertex {
    float x, y;
    float r, g, b;
};
// The quarters, a bar that moves over their middle and a stepped slope for anti-aliasing.
std::vector<Rect> scene(int frame);
// Stripes all over the scene() as well, clear of the spots Screen looks at. They
// move together, as a turning camera moves everything, or stand still.
enum class Stripes { None, Still, Moving };
extern Stripes stripes;
std::vector<Vertex> triangles(int frame);

// What a game wants, and what the engine told it.
struct Game {
    int samples = 0;            // MSAA it asks for
    bool screenPixels = false;  // sizes its viewport by the display, as some engines do
    bool byWindow = false;      // sizes its swapchain by the window alone, whatever its surface says
    bool byArguments = false;   // sizes it by displayWidth and displayHeight, from its launch arguments
    int displayWidth = 0, displayHeight = 0;
    // Filled in by start().
    std::string gpu, vendor, version;
    int width = 0, height = 0;  // the size it was told to draw at
    int gotSamples = -1;
    std::string error;

    virtual ~Game() = default;
    virtual bool start(ANativeWindow* window) = 0;
    virtual bool draw(int frame) = 0;
    virtual void stop() = 0;
};
std::unique_ptr<Game> glesGame(int major, int minor);
// |copy|: through a second Vulkan loader the game opens itself, as emulators do for their own driver.
std::unique_ptr<Game> vulkanGame(bool copy);
// No graphics API: pixels written straight into the window's buffers.
std::unique_ptr<Game> cpuGame();

// A finger's place on the window, and where it came from; parts of its width and height.
struct Finger {
    float x, y, fromX, fromY;
};
const std::vector<Finger>& fingers();
AInputQueue* inputQueue(JNIEnv* env, jobject queue);
// What Java tells the engine for a game drawn |width| wide in its window.
void useDensity(int width, int windowWidth);
// Reads the queued fingers() as a game whose controls are laid out in that size:
// what is wrong, or nothing when each finger is where the player put it.
std::string misplaced(AInputQueue* queue, int layoutWidth, int layoutHeight);
// The same for the density: its controls must keep their size on the display.
std::string wrongDensity(int layoutWidth, int windowWidth);

// Stands in for the display: takes every frame and looks at its pixels.
class Screen {
public:
    Screen(int width, int height);
    ~Screen();
    ANativeWindow* window() const { return window_; }
    // Whether the window says it is turned: its width and height swapped, as before the display rotates.
    void turn(bool turned);
    // How a color must look after the engine's color settings.
    Color (*expected)(Color) = nullptr;

    struct Report {
        int frames = 0, wrong = 0, width = 0, height = 0;
        int lastWrong = 0;  // the number of the last bad frame
        int soft = 0;       // most pixels in one frame that are no color of the scene: edges the engine blended
        Color patch{};      // the textured square, where a game has one
        std::string first;  // what was wrong with the first bad frame
    };
    Report report();
    void look(void* reader);

private:
    void* reader_ = nullptr;
    ANativeWindow* window_ = nullptr;
    std::mutex mutex_;
    Report report_;
};

}  // namespace render
