#pragma once
// Frame Generation v2.
//
// The game renders into an AImageReader that stands in for its window. A
// presenter thread with its own GLES 3.1 context owns the real window: for
// every new game frame it estimates optical flow once (hierarchical block
// matching on a luma pyramid, after AMD FidelityFX Optical Flow) and then
// presents the interpolated in-between frames followed by the real frame,
// paced with eglPresentationTimeANDROID. The game thread only queues its
// frame and, at most one frame ahead of the presenter, waits for it to be
// taken. See README.md in this directory.
#include <android/native_window.h>
#include <cstdint>
#include <memory>

namespace fgv2 {

class Session;

// Frames per real frame: 1 (off), 2, 4, 8 or 16. Applies live to running sessions.
void configure(int multiplier);
int multiplier();

// Display ceiling in Hz (0 = unknown) and the real-frame cap period in ns
// (0 = none). The presenter derives the number of phases from these.
void setPacing(float displayHz, int64_t sourceCapNs);

// True on the presenter thread. Every hook on EGL, GLES or ANativeWindow
// entry points must call straight through to the original when this is set.
bool onPresenterThread();

// Counts frames the presenter generated (for the FPS overlay).
void setGeneratedFrameCallback(void (*callback)());

// Creates a redirect for |window| at the given buffer size. Returns nullptr
// when the device lacks the required APIs (Android 8.0+, GLES 3 and
// EGL_ANDROID_get_native_client_buffer) or the presenter could not start; the
// caller then renders to |window| as usual.
std::shared_ptr<Session> createSession(ANativeWindow* window, int width, int height);

// The window the game must render into instead of the real one.
ANativeWindow* sessionWindow(const std::shared_ptr<Session>& session);

// The size of the session's real window, as it is without the presenter's
// fixed buffer size for scaled frames. False until the presenter has run.
bool sessionWindowSize(const std::shared_ptr<Session>& session, int* width, int* height);

// Called on the game thread right after a frame was queued to sessionWindow().
// Waits, bounded, until the presenter has taken the previous frame.
void sourceQueued(const std::shared_ptr<Session>& session);

// Stops the presenter and frees the reader. Call after the game's EGL
// surface or Vulkan surface on sessionWindow() was destroyed.
void destroySession(std::shared_ptr<Session>& session);

}  // namespace fgv2
