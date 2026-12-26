#pragma once
// RenderLog: a wrapper in front of every EGL, GLES and Vulkan entry point, for
// finding out what a game draws. It counts the calls of each function per
// frame, logs the arguments of the first calls and of whole frames now and
// then, and decodes what frame generation could use: shader sources, uniform
// values (camera matrices), framebuffers and their depth attachments, render
// passes and draw counts. It changes nothing the game draws.
//
// Experimental (branch depth). Off unless VIRTUAL_RENDER_LOG=true is in the profile or
// the system property debug.robian.render_log is 1. The log goes to logcat under
// the tag RenderLog (`su -c logcat -s RenderLog` in Termux), and to a file
// when VIRTUAL_RENDER_LOG_FILE names one the game process may write.
//
// See renderlog/README.md for the keys and how to read the log.
#include <string>

namespace robian::render_log {

struct Options {
    bool enabled = false;
    // Calls of each function logged with their arguments before the first
    // capture, so every function the game uses shows up once.
    int firstCalls = 3;
    // A whole frame, every call with its arguments, every this many seconds
    // (0: never).
    int captureEverySeconds = 10;
    // At most this many lines per captured frame.
    int captureLines = 20000;
    // Per-frame call counts and the frame's passes every this many seconds.
    int summarySeconds = 5;
    // Also append the log to this file ("": logcat only).
    std::string file;
};

// Options from profile text (VIRTUAL_RENDER_LOG, VIRTUAL_RENDER_LOG_FIRST, VIRTUAL_RENDER_LOG_CAPTURE_EVERY,
// VIRTUAL_RENDER_LOG_CAPTURE_LINES, VIRTUAL_RENDER_LOG_SUMMARY, VIRTUAL_RENDER_LOG_FILE), with the
// system property debug.robian.render_log=1 turning it on as well.
Options optionsFromProfile(const std::string& profile);
void configure(const Options& options);
bool enabled();

// Hooks every entry point of libEGL, libGLESv2/v3 and libvulkan that no other
// part of the engine hooked already. Call after the engine's own hooks.
void install();

// For eglGetProcAddress / vkGet*ProcAddr results: returns a wrapper in front of
// |resolved|, or |resolved| itself when RenderLog is off, the name is unknown,
// or the function is already hooked at that address.
void* route(const char* name, void* resolved);

// For engine hooks that own a function and keep a pointer to its original:
// returns a wrapper in front of |original|, so RenderLog sees the calls as the
// engine passes them on. |original| itself when RenderLog is off.
void* engineOriginal(const char* name, void* original);

// The end of a game frame. The engine calls it from its own swap and present
// hooks; RenderLog's eglSwapBuffers / vkQueuePresentKHR wrappers call it when
// the engine does not hook those.
void frameEnd(const char* api);

// Calls on threads where this returns true are passed through untouched (the
// frame generation presenter). Also muted: Android's UI thread "RenderThread".
void setMutePredicate(bool (*predicate)());

// While one is alive on a thread, that thread's calls are not counted or
// logged (the engine's own drawing inside the game's swap).
class Mute {
public:
    Mute();
    ~Mute();
    Mute(const Mute&) = delete;
    Mute& operator=(const Mute&) = delete;
};

// For engine hooks that own a function RenderLog would otherwise wrap.
namespace gles {
void notifyBindFramebuffer(unsigned target, unsigned framebuffer);
}

// Captures the next frame whole, as if the capture interval had run out.
void requestCapture();

// Tests: every emitted line also goes here.
void setLineSink(void (*sink)(const char* line));

}  // namespace robian::render_log
