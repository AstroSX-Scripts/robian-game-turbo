#pragma once
// SceneCapture's captures as GLES buffers, and a check of one against the frame.
#include "scenecapture.h"
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>
#include <GLES3/gl31.h>
#include <vector>

namespace robian::scene_capture {

// What a grid of a capture's pixels shows.
struct Probe {
    float lowest = 0, highest = 0;  // depth values, as the game stores them
    float cleared = 0;              // share of pixels at depth 0 or 1: sky, or nothing drawn
    // Share of pixels whose colour is the shown frame's: all but the HUD when
    // the capture belongs to that frame.
    float same = 0;
};

// Lives on one thread with a current GLES 3.1 context.
class GlReader {
public:
    // The capture as a shader storage buffer; 0 when the driver cannot. The
    // GPU's reads must be done before the capture is released.
    GLuint buffer(const Frame& frame);
    // |texture| is the shown frame, of the capture's size, top row first.
    // Waits for the GPU.
    bool probe(const Frame& frame, GLuint texture, Probe& out);
    void release();

private:
    struct Import {
        uint64_t slot;
        GLuint buffer;
    };
    std::vector<Import> imports_;
    GLuint program_ = 0, result_ = 0;
    bool failed_ = false;
};

}  // namespace robian::scene_capture
