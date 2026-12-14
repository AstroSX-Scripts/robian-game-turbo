#pragma once
// Synthetic scenes drawn on the CPU with a known truth at any phase: the
// scenes of the host quality check (Bcore's framegen_v2_quality), the same
// pictures pixel for pixel, plus a still scene, a scene cut and a zoom.
// Images are RGBA8, top row first.
#include <string>
#include <vector>

namespace fgtest {

using Image = std::vector<unsigned char>;

// seed < 0: a flat colour (no texture), like a plain moving square.
struct Obj {
    float x, y, w, h, vx, vy;
    int seed;
};

// yaw/pitch (degrees per frame) turn a pinhole camera (90 degree horizontal
// field of view) inside a textured sphere. noise is per-frame grain over the
// left noiseWidth of the picture. cut: frames at s >= 1 show another place
// (a scene cut). zoom: the background scales by (1 + zoom) per frame.
struct Scene {
    std::string name;
    float bvx = 0, bvy = 0;
    std::vector<Obj> objects;
    bool hud = false;
    float yaw = 0, pitch = 0, noise = 0;
    bool flatBackground = false;
    float noiseWidth = 1.f;
    bool cut = false;
    float zoom = 0;
    // Mean PSNR (dB, x4 phases at 960x544) the host quality check reports in
    // FrameGenV2/README.md on llvmpipe; 0 when not documented there.
    double documented = 0;
    bool turning() const { return yaw != 0.f || pitch != 0.f; }
};

// The scene list at width x height (object positions follow the size).
std::vector<Scene> qualityScenes(int width, int height);

Image render(const Scene& scene, float s, int width, int height);

// Pixels covered by an object at phase s (where misplaced objects show).
std::vector<unsigned char> objectMask(const Scene& scene, float s, int width, int height);
// Pixels of the static HUD.
std::vector<unsigned char> hudMask(int width, int height);

Image blend(const Image& a, const Image& b, float t);

// PSNR of b against a (dB, 99 = identical). flip: b is bottom row first.
// mask: only pixels where mask != 0 count; -1 when none does.
double psnr(const Image& a, const Image& b, int width, int height, bool flip,
            const std::vector<unsigned char>* mask = nullptr);

}  // namespace fgtest
