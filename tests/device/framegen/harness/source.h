#pragma once
// A frame as the engine receives it: an external-OES texture over an
// EGLImage, the way the presenter imports each AImageReader buffer.
//  * "ahb" (Android): an AHardwareBuffer the GPU renders into, imported with
//    eglGetNativeClientBufferANDROID, which is the presenter's own path
//    (driver-side layout and compression included).
//  * "gltex": an EGLImage over a GL texture, for hosts without
//    AHardwareBuffer (and the quality harness under Bcore's tests).
#include "env.h"
#include <memory>
#include <string>
#include <vector>

namespace fgtest {

class FrameSource {
public:
    virtual ~FrameSource() = default;
    // kind "" picks "ahb" on Android, "gltex" elsewhere.
    static std::unique_ptr<FrameSource> create(Env& env, std::string kind, int width, int height, std::string& error);
    static std::string defaultKind();

    // Fills the frame with RGBA8 pixels, top row first.
    virtual void upload(const std::vector<unsigned char>& rgba) = 0;
    // A framebuffer that renders into the frame (GPU-drawn scenes).
    virtual GLuint framebuffer() const = 0;
    // What Gpu::ingest() samples.
    virtual GLuint external() const = 0;

    int width = 0, height = 0;
    std::string kind;
};

}  // namespace fgtest
