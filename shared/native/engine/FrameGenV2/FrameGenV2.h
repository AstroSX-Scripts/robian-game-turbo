#pragma once
// Frame generation.
//
// The game renders into an AImageReader that stands in for its window. A
// presenter thread with its own GLES 3.1 context owns the real window: for
// every new game frame it estimates optical flow once (hierarchical block
// matching on a luma pyramid, after AMD FidelityFX Optical Flow) and then
// presents the interpolated in-between frames followed by the real frame,
// spread over the game's frame period with eglPresentationTimeANDROID. The
// game thread only queues its frame and never waits for the presenter. See
// README.md in this directory.
#include <EGL/egl.h>
#include <android/native_window.h>
#include <cstdint>
#include <memory>

namespace fgv2 {

class Session;

// Frames per real frame: 1 (off) to kMaxMultiplier. Applies live to running sessions.
constexpr int kMaxMultiplier = 16;
void configure(int multiplier);
int multiplier();

// Display ceiling in Hz (0 = unknown) and the real-frame cap period in ns
// (0 = none). The presenter derives the number of phases from these.
void setPacing(float displayHz, int64_t sourceCapNs);

// Most frames a second, real and generated together (0 = no cap; default
// 120). The game's own rate is never limited: in-between frames fill what is
// left under the cap.
void setOutputCap(float fps);

// Frame generation mode: 0 Quality (default), 1 Game first (Mode in
// Pacing.h). Applies live to running sessions.
void setMode(int mode);

// Hardware motion search: where the GPU offers GL_QCOM_motion_estimation with
// 8x8 blocks (Adreno 7xx), the motion search starts from the GPU's hardware
// motion vectors instead of our coarse levels. Off by default; applies live.
void setHardwareMotion(bool on);

// Force generation: every real frame gets the full multiplier (within the
// output cap) even when generation slows the game, up to the display's rate:
// the load guard and Game first's steps are skipped, and KeepUp never goes
// below a frame for every refresh, unless the game itself is faster than that.
// Takes in fewer game frames where that makes room for more generated ones.
// Off by default; applies live.
void setForceGeneration(bool on);

// Width and height of the in-between frames, in percent of the window (50 to
// 100). Below 100 they are composed smaller and scaled up; real frames keep
// full size. 100 by default; applies live.
void setGeneratedScale(int percent);

// Frame blending, 0 (off) to 1: the part of a refresh over which frames
// beyond the display's rate are merged into the one it shows. Off, only the
// last one drawn for a refresh is shown.
void setFrameBlending(float shutter);

// True on the presenter thread. Every hook on EGL, GLES or ANativeWindow
// entry points must call straight through to the original when this is set.
bool onPresenterThread();

// Counts frames the presenter generated (for the FPS overlay).
void setGeneratedFrameCallback(void (*callback)());

// Post-processing of every frame the presenter shows, real and generated
// (motion blur, frame blending), on the presenter thread with its context
// current, just before the frame is queued. |intervalNs| is the time from the
// previous frame shown to this one, 0 for the first. |release| frees what
// |draw| made for the surface, before the presenter's context is destroyed.
// Low response time in a slow game: the newest real frame is shown on every
// refresh, moved to where the camera is by then, and no frames are generated.
// The host knows the camera; |warp| takes a screen position now (x, y from -1
// to 1, y up, and 1) to the one in the frame presented at |frameNs|, times a
// third coordinate that is positive in front of the camera. Row by row. False:
// camera unknown, the frame is treated as usual. Called on the presenter
// thread. nullptr, the default: off.
using ViewWarp = bool (*)(int64_t frameNs, float warp[9]);
void setViewWarp(ViewWarp warp);

using OutputEffect = void (*)(EGLDisplay display, EGLSurface surface, int64_t intervalNs);
using OutputEffectRelease = void (*)(EGLDisplay display, EGLSurface surface, EGLContext context);
void setOutputEffects(OutputEffect draw, OutputEffectRelease release);

// Creates a redirect for |window| at the given buffer size. Returns nullptr
// when the device lacks the required APIs (Android 8.0+, GLES 3 and
// EGL_ANDROID_get_native_client_buffer) or the presenter could not start; the
// caller then renders to |window| as usual.
std::shared_ptr<Session> createSession(ANativeWindow* window, int width, int height);

// The window the game must render into instead of the real one.
ANativeWindow* sessionWindow(const std::shared_ptr<Session>& session);

// Called on the game thread right after a frame was queued to sessionWindow().
// Counts it; never blocks.
void sourceQueued(const std::shared_ptr<Session>& session);
// Wall time the game's last acquire and present calls took (diagnostics).
void sourceWaits(const std::shared_ptr<Session>& session, int64_t acquireNs, int64_t presentNs);

// Stops the presenter and frees the reader. Call after the game's EGL
// surface or Vulkan surface on sessionWindow() was destroyed.
void destroySession(std::shared_ptr<Session>& session);

}  // namespace fgv2
