#include "cpu_scenes.h"
#include <algorithm>
#include <cmath>

namespace fgtest {
namespace {

float hashf(int x, int y, int s) {
    unsigned h = unsigned(x) * 374761393u + unsigned(y) * 668265263u + unsigned(s) * 2246822519u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return float((h ^ (h >> 16)) & 0xffff) / 65535.f;
}
float noise(float x, float y, int s) {  // value noise, bilinear
    const int ix = int(std::floor(x)), iy = int(std::floor(y));
    const float fx = x - ix, fy = y - iy;
    const float a = hashf(ix, iy, s), b = hashf(ix + 1, iy, s), c = hashf(ix, iy + 1, s), d = hashf(ix + 1, iy + 1, s);
    return (a * (1 - fx) + b * fx) * (1 - fy) + (c * (1 - fx) + d * fx) * fy;
}
void texel(float x, float y, int seed, float out[3]) {
    const float n = 0.55f * noise(x / 24.f, y / 24.f, seed) + 0.3f * noise(x / 7.f, y / 7.f, seed + 1) +
                    0.15f * noise(x / 2.5f, y / 2.5f, seed + 2);
    out[0] = n;
    out[1] = 0.6f * n + 0.4f * noise(x / 40.f, y / 40.f, seed + 3);
    out[2] = 1.f - n;
}
void objectColour(const Obj& o, float u, float v, float c[3]) {
    if (o.seed >= 0) {
        texel(u, v, o.seed, c);
        return;
    }
    c[0] = hashf(o.seed, 1, 3);
    c[1] = hashf(o.seed, 2, 3);
    c[2] = hashf(o.seed, 3, 3);
}
std::vector<Obj> randomShapes(int count, float speed, int seed, int W, int H) {
    std::vector<Obj> objects;
    for (int i = 0; i < count; ++i) {
        const float size = 16.f + 104.f * hashf(i, 1, seed), aspect = 0.6f + 0.8f * hashf(i, 2, seed);
        const float w = size, h = size * aspect;
        const float x = 40.f + (W - 80.f - w) * hashf(i, 3, seed), y = 40.f + (H - 80.f - h) * hashf(i, 4, seed);
        const float a = 6.2831853f * hashf(i, 5, seed), v = speed * (0.2f + 0.8f * hashf(i, 6, seed));
        objects.push_back({x, y, w, h, v * std::cos(a), v * std::sin(a), i % 2 ? 31 + i : -(1 + i)});
    }
    return objects;
}
void sphere(const Scene& sc, float px, float py, float s, int W, int H, float c[3]) {
    const float f = 0.5f * W;
    const float x = px - 0.5f * W, y = py - 0.5f * H;
    const float yaw = sc.yaw * s * 3.14159265f / 180.f, pitch = sc.pitch * s * 3.14159265f / 180.f;
    const float dx = x, dy = y, dz = f;
    const float cp = std::cos(pitch), sp = std::sin(pitch);
    const float ry = dy * cp - dz * sp;
    float rz = dy * sp + dz * cp;
    const float cy = std::cos(yaw), sy = std::sin(yaw);
    const float rx = dx * cy + rz * sy;
    rz = -dx * sy + rz * cy;
    const float lon = std::atan2(rx, rz), lat = std::atan2(ry, std::sqrt(rx * rx + rz * rz));
    texel(lon * f + 4000.f, lat * f + 4000.f, 7, c);
}
bool inHud(float px, float py) { return px > 24 && px < 330 && py > 24 && py < 70; }

}  // namespace

std::vector<Scene> qualityScenes(int W, int H) {
    // Positions are those of the host check at 960x544; on other sizes the
    // objects keep their place relative to the picture.
    const float sx = W / 960.f, sy = H / 544.f;
    auto obj = [&](float x, float y, float w, float h, float vx, float vy, int seed) {
        return Obj{x * sx, y * sy, w, h, vx, vy, seed};
    };
    std::vector<Scene> s;
    auto add = [&](Scene scene) { s.push_back(std::move(scene)); };
    Scene a;
    a = {};
    a.name = "pan+object+HUD";
    a.bvx = 10;
    a.bvy = 3;
    a.objects = {obj(300, 220, 180, 130, 26, -7, 11)};
    a.hud = true;
    a.documented = 37.78;
    add(a);
    a = {};
    a.name = "fast pan";
    a.bvx = 34;
    a.objects = {obj(200, 250, 160, 120, 54, 18, 11)};
    a.hud = true;
    a.documented = 33.19;
    add(a);
    a = {};
    a.name = "two objects crossing";
    a.objects = {obj(120, 150, 170, 140, 60, 10, 11), obj(640, 260, 150, 150, -55, -12, 21)};
    a.hud = true;
    a.documented = 33.49;
    add(a);
    a = {};
    a.name = "camera pan only";
    a.bvx = 14;
    a.bvy = -6;
    a.documented = 41.72;
    add(a);
    const struct {
        float yaw, pitch;
        double doc;
    } turns[] = {{3, 0, 37.73}, {6, 1, 33.21}, {10, -1.5f, 27.46}, {15, 1, 26.50}, {20, -3, 24.18}, {30, 2, 22.77}};
    for (auto t : turns) {
        a = {};
        a.name = "turn " + std::to_string(int(t.yaw)) + " deg/frame";
        a.hud = true;
        a.yaw = t.yaw;
        a.pitch = t.pitch;
        a.documented = t.doc;
        add(a);
    }
    a = {};
    a.name = "turn 6 noisy";
    a.hud = true;
    a.yaw = 6;
    a.pitch = 1;
    a.noise = 0.25f;
    a.documented = 19.42;
    add(a);
    a = {};
    a.name = "square line";
    a.objects = {obj(300, 200, 64, 64, 14, 6, -5)};
    a.documented = 38.40;
    add(a);
    a = {};
    a.name = "square line fast";
    a.objects = {obj(200, 200, 64, 64, 44, 10, -5)};
    add(a);
    a = {};
    a.name = "square line flat bg";
    a.objects = {obj(300, 200, 64, 64, 24, 0, -5)};
    a.flatBackground = true;
    add(a);
    a = {};
    a.name = "small fast object";
    a.bvx = 10;
    a.bvy = 3;
    a.objects = {obj(400, 260, 36, 36, 52, -14, 11)};
    a.hud = true;
    add(a);
    a = {};
    a.name = "random shapes 20";
    a.objects = randomShapes(20, 40.f, 3, W, H);
    a.documented = 28.53;
    add(a);
    a = {};
    a.name = "random shapes 40 fast";
    a.objects = randomShapes(40, 70.f, 5, W, H);
    add(a);
    a = {};
    a.name = "turn 6 + edge object";
    a.objects = {Obj{W - 130.f, 200 * sy, 70, 70, -34, 12, 11}};
    a.hud = true;
    a.yaw = 6;
    a.pitch = 1;
    add(a);
    a = {};
    a.name = "turn 15 + edge object";
    a.objects = {Obj{W - 150.f, 230 * sy, 80, 80, -40, -10, -9}};
    a.hud = true;
    a.yaw = 15;
    a.pitch = 1;
    a.documented = 24.70;
    add(a);
    a = {};
    a.name = "pan + grain on left 45%";
    a.bvx = 12;
    a.bvy = 4;
    a.objects = {obj(560, 240, 120, 90, 20, -6, 11)};
    a.hud = true;
    a.noise = 0.3f;
    a.noiseWidth = 0.45f;
    add(a);
    a = {};
    a.name = "pan + grain on left 70%";
    a.bvx = 12;
    a.bvy = 4;
    a.objects = {obj(640, 240, 120, 90, 20, -6, 11)};
    a.hud = true;
    a.noise = 0.3f;
    a.noiseWidth = 0.7f;
    add(a);
    // Added for the device suite.
    a = {};
    a.name = "slow pan";
    a.bvx = 2;
    a.bvy = 1;
    a.hud = true;
    add(a);
    a = {};
    a.name = "vertical pan";
    a.bvy = 18;
    a.objects = {obj(420, 180, 140, 110, -12, 20, 11)};
    a.hud = true;
    add(a);
    a = {};
    a.name = "zoom in";
    a.zoom = 0.04f;
    a.hud = true;
    add(a);
    a = {};
    a.name = "still";
    a.objects = {obj(300, 220, 180, 130, 0, 0, 11)};
    a.hud = true;
    add(a);
    a = {};
    a.name = "scene cut";
    a.bvx = 10;
    a.bvy = 3;
    a.objects = {obj(300, 220, 180, 130, 26, -7, 11)};
    a.hud = true;
    a.cut = true;
    add(a);
    return s;
}

Image render(const Scene& sc, float s, int W, int H) {
    Image img(size_t(W) * H * 4);
    const bool other = sc.cut && s >= 1.f;  // the frame after a cut
    const int background = other ? 53 : 7;
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) {
            float c[3];
            const float px = x + 0.5f, py = y + 0.5f;
            bool done = false;
            const bool hud = sc.hud && inHud(px, py);
            if (hud) {  // static HUD: stripes
                const float v = (int(px) / 3 + int(py) / 9) % 2 ? 0.95f : 0.1f;
                c[0] = c[1] = c[2] = v;
                done = true;
            }
            for (int i = int(sc.objects.size()) - 1; i >= 0 && !done && !other; --i) {
                const Obj& o = sc.objects[i];
                const float ox = o.x + o.vx * s, oy = o.y + o.vy * s;
                if (px >= ox && px < ox + o.w && py >= oy && py < oy + o.h) {
                    objectColour(o, px - ox, py - oy, c);
                    done = true;
                }
            }
            if (!done && sc.turning()) {
                sphere(sc, px, py, s, W, H, c);
                done = true;
            }
            if (!done && sc.flatBackground) {
                c[0] = 0.2f;
                c[1] = 0.25f;
                c[2] = 0.3f;
                done = true;
            }
            if (!done) {
                float bx = px + sc.bvx * s, by = py + sc.bvy * s;
                if (sc.zoom != 0.f) {  // zoom about the centre
                    const float k = 1.f / std::pow(1.f + sc.zoom, s);
                    bx = (px - 0.5f * W) * k + 0.5f * W;
                    by = (py - 0.5f * H) * k + 0.5f * H;
                }
                texel(bx, by, background, c);
            }
            // Grain is new every frame; a game draws its HUD over it.
            if (sc.noise > 0.f && px < sc.noiseWidth * W && !hud) {
                const int seed = 900 + int(s * 8.f + 0.5f);
                for (int k = 0; k < 3; ++k) c[k] += (hashf(x, y, seed + k) - 0.5f) * sc.noise;
            }
            unsigned char* p = &img[(size_t(y) * W + x) * 4];
            for (int k = 0; k < 3; ++k) p[k] = (unsigned char)std::lround(std::fmin(1.f, std::fmax(0.f, c[k])) * 255.f);
            p[3] = 255;
        }
    return img;
}

std::vector<unsigned char> objectMask(const Scene& sc, float s, int W, int H) {
    std::vector<unsigned char> mask(size_t(W) * H, 0);
    for (const Obj& o : sc.objects) {
        const float ox = o.x + o.vx * s, oy = o.y + o.vy * s;
        for (int y = std::max(0, int(oy)); y < std::min(H, int(oy + o.h) + 1); ++y)
            for (int x = std::max(0, int(ox)); x < std::min(W, int(ox + o.w) + 1); ++x) {
                const float px = x + 0.5f, py = y + 0.5f;
                if (px >= ox && px < ox + o.w && py >= oy && py < oy + o.h) mask[size_t(y) * W + x] = 1;
            }
    }
    return mask;
}

std::vector<unsigned char> hudMask(int W, int H) {
    std::vector<unsigned char> mask(size_t(W) * H, 0);
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) mask[size_t(y) * W + x] = inHud(x + 0.5f, y + 0.5f) ? 1 : 0;
    return mask;
}

Image blend(const Image& a, const Image& b, float t) {
    Image out(a.size());
    for (size_t i = 0; i < a.size(); ++i) out[i] = (unsigned char)std::lround(a[i] * (1 - t) + b[i] * t);
    return out;
}

double psnr(const Image& a, const Image& b, int W, int H, bool flip, const std::vector<unsigned char>* mask) {
    double se = 0;
    long n = 0;
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) {
            if (mask && !(*mask)[size_t(y) * W + x]) continue;
            const int yy = flip ? H - 1 - y : y;
            for (int k = 0; k < 3; ++k) {
                const double d = double(a[(size_t(y) * W + x) * 4 + k]) - double(b[(size_t(yy) * W + x) * 4 + k]);
                se += d * d;
                ++n;
            }
        }
    if (!n) return -1.0;
    const double mse = se / double(n);
    return mse <= 1e-9 ? 99.0 : 10.0 * std::log10(255.0 * 255.0 / mse);
}

}  // namespace fgtest
