// Host quality and cost check of fgv2::Gpu (Interpolator.cpp) on Mesa surfaceless EGL
// against synthetic scenes with known in-between frames.
#include "Internal.h"
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2ext.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace fgv2 { Pacing pacing() { return {2, 60.f, 0}; } void notifyGenerated() {} void markPresenterThread() {}
int64_t nowNs() { return 0; } bool onPresenterThread() { return true; } }

static int W = getenv("HW") ? atoi(getenv("HW")) : 960, H = getenv("HH") ? atoi(getenv("HH")) : 544;
static float hashf(int x, int y, int s) {
    unsigned h = unsigned(x) * 374761393u + unsigned(y) * 668265263u + unsigned(s) * 2246822519u;
    h = (h ^ (h >> 13)) * 1274126177u; return float((h ^ (h >> 16)) & 0xffff) / 65535.f;
}
static float noise(float x, float y, int s) {  // value noise, bilinear
    int ix = int(std::floor(x)), iy = int(std::floor(y)); float fx = x - ix, fy = y - iy;
    float a = hashf(ix, iy, s), b = hashf(ix + 1, iy, s), c = hashf(ix, iy + 1, s), d = hashf(ix + 1, iy + 1, s);
    return (a * (1 - fx) + b * fx) * (1 - fy) + (c * (1 - fx) + d * fx) * fy;
}
static void texel(float x, float y, int seed, float out[3]) {
    float n = 0.55f * noise(x / 24.f, y / 24.f, seed) + 0.3f * noise(x / 7.f, y / 7.f, seed + 1) + 0.15f * noise(x / 2.5f, y / 2.5f, seed + 2);
    out[0] = n; out[1] = 0.6f * n + 0.4f * noise(x / 40.f, y / 40.f, seed + 3); out[2] = 1.f - n;
}
struct Obj { float x, y, w, h, vx, vy; int seed; };
// yaw/pitch (degrees per frame) turn a pinhole camera (90 degree horizontal
// field of view) inside a textured sphere: a game camera turning, where the
// screen edges move up to twice as fast as the centre and rows bend. noise is
// a per-frame temporal sensor/grain amplitude that makes most blocks fail the
// match test (forcing the global hold) without moving the geometry.
struct Scene { const char* name; float bvx, bvy; std::vector<Obj> objects; bool hud; float yaw = 0.f, pitch = 0.f; float noise = 0.f; };
static void sphere(const Scene& sc, float px, float py, float s, float c[3]) {
    const float f = 0.5f * W;
    const float x = px - 0.5f * W, y = py - 0.5f * H;
    const float yaw = sc.yaw * s * 3.14159265f / 180.f, pitch = sc.pitch * s * 3.14159265f / 180.f;
    // Ray in camera space, rotated by pitch (about x) then yaw (about y).
    float dx = x, dy = y, dz = f;
    const float cp = std::cos(pitch), sp = std::sin(pitch);
    float ry = dy * cp - dz * sp, rz = dy * sp + dz * cp;
    const float cy = std::cos(yaw), sy = std::sin(yaw);
    float rx = dx * cy + rz * sy;
    rz = -dx * sy + rz * cy;
    const float lon = std::atan2(rx, rz), lat = std::atan2(ry, std::sqrt(rx * rx + rz * rz));
    texel(lon * f + 4000.f, lat * f + 4000.f, 7, c);
}
static std::vector<unsigned char> render(const Scene& sc, float s) {
    std::vector<unsigned char> img(W * H * 4);
    for (int y = 0; y < H; ++y) for (int x = 0; x < W; ++x) {
        float c[3];
        float px = x + 0.5f, py = y + 0.5f;
        bool done = false;
        if (sc.hud && px > 24 && px < 330 && py > 24 && py < 70) {  // static HUD: stripes
            float v = (int(px) / 3 + int(py) / 9) % 2 ? 0.95f : 0.1f; c[0] = c[1] = c[2] = v; done = true;
        }
        for (int i = int(sc.objects.size()) - 1; i >= 0 && !done; --i) {
            const Obj& o = sc.objects[i];
            float ox = o.x + o.vx * s, oy = o.y + o.vy * s;
            if (px >= ox && px < ox + o.w && py >= oy && py < oy + o.h) { texel(px - ox, py - oy, o.seed, c); done = true; }
        }
        if (!done && (sc.yaw != 0.f || sc.pitch != 0.f)) { sphere(sc, px, py, s, c); done = true; }
        if (!done) texel(px + sc.bvx * s, py + sc.bvy * s, 7, c);
        static const float noiseOverride = getenv("NOISE") ? float(atof(getenv("NOISE"))) : -1.f;
        const float noise = noiseOverride >= 0.f ? noiseOverride : sc.noise;
        if (noise > 0.f) {
            // Independent grain per rendered phase: the geometry is unchanged
            // but almost every block's match cost rises above the scene-cut
            // threshold, which is what forces the global hold in a real game.
            int seed = 900 + int(s * 8.f + 0.5f);
            for (int k = 0; k < 3; ++k) c[k] += (hashf(x, y, seed + k) - 0.5f) * noise;
        }
        for (int k = 0; k < 3; ++k) img[(y * W + x) * 4 + k] = (unsigned char)std::lround(std::fmin(1.f, std::fmax(0.f, c[k])) * 255.f);
        img[(y * W + x) * 4 + 3] = 255;
    }
    return img;
}
static void worldRay(const Scene& sc, float px, float py, float s, float& lon, float& lat) {
    const float f = 0.5f * W;
    const float x = px - 0.5f * W, y = py - 0.5f * H;
    const float yaw = sc.yaw * s * 3.14159265f / 180.f, pitch = sc.pitch * s * 3.14159265f / 180.f;
    float dx = x, dy = y, dz = f;
    const float cp = std::cos(pitch), sp = std::sin(pitch);
    float ry = dy * cp - dz * sp, rz = dy * sp + dz * cp;
    const float cy = std::cos(yaw), sy = std::sin(yaw);
    float rx = dx * cy + rz * sy;
    rz = -dx * sy + rz * cy;
    lon = std::atan2(rx, rz);
    lat = std::atan2(ry, std::sqrt(rx * rx + rz * rz));
}
static bool project(const Scene& sc, float lon, float lat, float s, float& px, float& py) {
    const float f = 0.5f * W;
    const float yaw = sc.yaw * s * 3.14159265f / 180.f, pitch = sc.pitch * s * 3.14159265f / 180.f;
    const float rx = std::cos(lat) * std::sin(lon), ry = std::sin(lat), rz = std::cos(lat) * std::cos(lon);
    const float cy = std::cos(yaw), sy = std::sin(yaw);
    const float dx = rx * cy - rz * sy;
    const float rz1 = rx * sy + rz * cy;
    const float cp = std::cos(pitch), sp = std::sin(pitch);
    const float dy = ry * cp + rz1 * sp;
    const float dz = -ry * sp + rz1 * cp;
    if (dz <= 1e-6f) return false;
    px = dx / dz * f + 0.5f * W;
    py = dy / dz * f + 0.5f * H;
    return true;
}
static void sampleBilinear(const std::vector<unsigned char>& img, float px, float py, float out[3]) {
    int x0 = int(std::floor(px)), y0 = int(std::floor(py));
    float fx = px - x0, fy = py - y0;
    for (int k = 0; k < 3; ++k) {
        auto at = [&](int x, int y) { return float(img[(std::clamp(y, 0, H - 1) * W + std::clamp(x, 0, W - 1)) * 4 + k]); };
        out[k] = (at(x0, y0) * (1 - fx) + at(x0 + 1, y0) * fx) * (1 - fy) +
                 (at(x0, y0 + 1) * (1 - fx) + at(x0 + 1, y0 + 1) * fx) * fy;
    }
}
// Upper bound for any rotation-only reprojection of this pair: sample the
// world ray seen at phase t from whichever real frame contains it.
static std::vector<unsigned char> oracleTurn(const Scene& sc, const std::vector<unsigned char>& f0,
                                             const std::vector<unsigned char>& f1, float t) {
    std::vector<unsigned char> img(W * H * 4);
    for (int y = 0; y < H; ++y) for (int x = 0; x < W; ++x) {
        float lon, lat;
        worldRay(sc, x + 0.5f, y + 0.5f, t, lon, lat);
        float px0, py0, px1, py1, c[3];
        bool in0 = project(sc, lon, lat, 0.f, px0, py0) && px0 >= 0 && py0 >= 0 && px0 < W && py0 < H;
        bool in1 = project(sc, lon, lat, 1.f, px1, py1) && px1 >= 0 && py1 >= 0 && px1 < W && py1 < H;
        if (in0) sampleBilinear(f0, px0, py0, c);
        else if (in1) sampleBilinear(f1, px1, py1, c);
        else { float v = 0.5f; c[0] = c[1] = c[2] = v; }
        bool hud = sc.hud && x + 0.5f > 24 && x + 0.5f < 330 && y + 0.5f > 24 && y + 0.5f < 70;
        for (int k = 0; k < 3; ++k) {
            float value = hud ? float(f0[(y * W + x) * 4 + k]) : c[k];
            img[(y * W + x) * 4 + k] = (unsigned char)std::lround(std::fmin(1.f, std::fmax(0.f, value / 255.f)) * 255.f);
        }
        img[(y * W + x) * 4 + 3] = 255;
    }
    return img;
}

static double psnr(const std::vector<unsigned char>& a, const std::vector<unsigned char>& b, bool flip) {
    double se = 0; long n = 0;
    for (int y = 0; y < H; ++y) for (int x = 0; x < W; ++x) for (int k = 0; k < 3; ++k) {
        int yy = flip ? H - 1 - y : y;
        double d = double(a[(y * W + x) * 4 + k]) - double(b[(yy * W + x) * 4 + k]); se += d * d; ++n;
    }
    double mse = se / n; return mse <= 1e-9 ? 99.0 : 10.0 * std::log10(255.0 * 255.0 / mse);
}

int main() {
    auto getDisplay = (PFNEGLGETPLATFORMDISPLAYEXTPROC)eglGetProcAddress("eglGetPlatformDisplayEXT");
    EGLDisplay dpy = getDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr);
    if (!eglInitialize(dpy, nullptr, nullptr)) { printf("no egl\n"); return 1; }
    eglBindAPI(EGL_OPENGL_ES_API);
    const EGLint cfgAttr[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT,
                              EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_NONE};
    EGLConfig cfg; EGLint n = 0; eglChooseConfig(dpy, cfgAttr, &cfg, 1, &n);
    if (!n) { printf("no config\n"); return 1; }
    const EGLint pb[] = {EGL_WIDTH, W, EGL_HEIGHT, H, EGL_NONE};
    EGLSurface surf = eglCreatePbufferSurface(dpy, cfg, pb);
    const EGLint ctxAttr[] = {EGL_CONTEXT_MAJOR_VERSION_KHR, 3, EGL_CONTEXT_MINOR_VERSION_KHR, 1, EGL_NONE};
    EGLContext ctx = eglCreateContext(dpy, cfg, EGL_NO_CONTEXT, ctxAttr);
    if (!eglMakeCurrent(dpy, surf, surf, ctx)) { printf("no current\n"); return 1; }
    auto createImage = (PFNEGLCREATEIMAGEKHRPROC)eglGetProcAddress("eglCreateImageKHR");
    auto imageTarget = (PFNGLEGLIMAGETARGETTEXTURE2DOESPROC)eglGetProcAddress("glEGLImageTargetTexture2DOES");
    fprintf(stderr, "GL %s / %s\n", glGetString(GL_VERSION), glGetString(GL_RENDERER));

    std::vector<Scene> scenes = {
        {"pan+object+HUD", 10.f, 3.f, {{300, 220, 180, 130, 26, -7, 11}}, true},
        {"fast pan", 34.f, 0.f, {{200, 250, 160, 120, 54, 18, 11}}, true},
        {"two objects crossing", 0.f, 0.f, {{120, 150, 170, 140, 60, 10, 11}, {640, 260, 150, 150, -55, -12, 21}}, true},
        {"camera pan only", 14.f, -6.f, {}, false},
        // A game at 20 fps turning its camera: 3, 6 and 10 degrees a frame
        // (60, 120 and 200 degrees a second), about 25 to 160 pixels a frame.
        {"turn 3 deg/frame", 0.f, 0.f, {}, true, 3.f, 0.f},
        {"turn 6 deg/frame", 0.f, 0.f, {}, true, 6.f, 1.f},
        {"turn 10 deg/frame", 0.f, 0.f, {}, true, 10.f, -1.5f},
        // The collapse zone of the block matcher: a 10 fps game turning at
        // 200 to 300 degrees a second (20, 30 degrees a frame) and the
        // boundary between them. The pixel shift is ~175 px at the centre and
        // over 500 px at the edges for 20 degrees at 960 px width.
        {"turn 15 deg/frame", 0.f, 0.f, {}, true, 15.f, 1.f},
        {"turn 20 deg/frame", 0.f, 0.f, {}, true, 20.f, -3.f},
        {"turn 30 deg/frame", 0.f, 0.f, {}, true, 30.f, 2.f},
        // A turn under heavy per-frame grain: almost every block's match cost
        // is above the scene-cut threshold, so the global hold would otherwise
        // replace every in-between frame with the nearer real one.
        {"turn 6 noisy", 0.f, 0.f, {}, true, 6.f, 1.f, 0.25f},
    };
    if (getenv("ONLY")) {
        std::vector<Scene> kept;
        for (const Scene& sc : scenes) if (std::strstr(sc.name, getenv("ONLY"))) kept.push_back(sc);
        scenes = kept;
    }
    const int phases = 4;  // x4: t = 0.25, 0.5, 0.75
    double totalPhaseMs = 0, totalAnalyzeMs = 0; int phaseCount = 0, analyzeCount = 0;
    for (const Scene& sc : scenes) {
        fgv2::Gpu gpu;
        if (!gpu.init(true) || !gpu.interpolationAvailable()) { printf("gpu init failed\n"); return 1; }
        auto f0 = render(sc, 0.f), f1 = render(sc, 1.f);
        GLuint ext[2];
        for (int i = 0; i < 2; ++i) {
            GLuint tex; glGenTextures(1, &tex); glBindTexture(GL_TEXTURE_2D, tex);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, W, H, 0, GL_RGBA, GL_UNSIGNED_BYTE, (i ? f1 : f0).data());
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            EGLImageKHR img = createImage(dpy, ctx, EGL_GL_TEXTURE_2D_KHR, (EGLClientBuffer)(uintptr_t)tex, nullptr);
            glGenTextures(1, &ext[i]); glBindTexture(GL_TEXTURE_EXTERNAL_OES, ext[i]); imageTarget(GL_TEXTURE_EXTERNAL_OES, img);
        }
        // Warm-up (shader JIT), then timed runs.
        gpu.ingest(ext[0], W, H); gpu.ingest(ext[1], W, H); gpu.analyze(); gpu.drawPhase(0.5f, W, H); glFinish();
        for (int rep = 0; rep < 3; ++rep) {
            gpu.ingest(ext[0], W, H);
            gpu.ingest(ext[1], W, H);
            glFinish();
            auto a0 = std::chrono::steady_clock::now();
            gpu.analyze(); glFinish();
            totalAnalyzeMs += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - a0).count(); ++analyzeCount;
            for (int p = 1; p < 4; ++p) {
                auto t0 = std::chrono::steady_clock::now();
                gpu.drawPhase(p / 4.f, W, H); glFinish();
                totalPhaseMs += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count(); ++phaseCount;
            }
        }
        std::vector<unsigned char> out(W * H * 4);
        gpu.drawCurrent(W, H); glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, out.data());
        const bool flip = psnr(f1, out, true) > psnr(f1, out, false);
        printf("%-22s", sc.name);
        double sum = 0, sumBlend = 0, sumNearest = 0;
        for (int p = 1; p < phases; ++p) {
            float t = float(p) / phases;
            auto truth = render(sc, t);
            gpu.drawPhase(t, W, H);
            glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, out.data());
            double q = psnr(truth, out, flip);
            std::vector<unsigned char> blend(W * H * 4);
            for (size_t i = 0; i < blend.size(); ++i) blend[i] = (unsigned char)std::lround(f0[i] * (1 - t) + f1[i] * t);
            sum += q; sumBlend += psnr(truth, blend, false); sumNearest += psnr(truth, t < 0.5f ? f0 : f1, false);
            printf("  t=%.2f %5.2f dB", t, q);
        }
        printf("  | mean %5.2f dB (plain blend %5.2f, nearest frame %5.2f)\n", sum / (phases - 1), sumBlend / (phases - 1), sumNearest / (phases - 1));
        if (sc.yaw != 0.f || sc.pitch != 0.f) {
            double sumOracle = 0;
            for (int p = 1; p < phases; ++p) {
                float t = float(p) / phases;
                auto truth = render(sc, t);
                auto oracle = oracleTurn(sc, f0, f1, t);
                // The oracle image is top-row-first like render(); compare without flip.
                sumOracle += psnr(truth, oracle, false);
            }
            printf("  | oracle rotation reprojection %5.2f dB (ceiling for this pair)\n", sumOracle / (phases - 1));
        }
        gpu.release();
    }
    printf("analysis %.1f ms per real frame, %.1f ms per in-between frame (llvmpipe, CPU-rendered: relative only)\n",
           totalAnalyzeMs / analyzeCount, totalPhaseMs / phaseCount);
    return 0;
}
