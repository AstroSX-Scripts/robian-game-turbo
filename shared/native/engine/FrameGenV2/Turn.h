#pragma once
// How far the camera turned between two frames, from tiny copies of them. The
// block search loses fast turns and takes flat areas (sky, dark) for still ones;
// matching the whole picture at once does not. No GL here; tested by
// framegen_v2_follow_test.cpp.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <vector>

namespace fgv2 {

// Brightness of a frame, top row first.
struct Small {
    int width = 0, height = 0;
    int64_t stamp = 0;
    std::vector<uint8_t> pixels;
};

// How a camera turns: |x| sideways around the world's vertical, |y| up or down,
// in half widths of the picture, exact at the centre. |tilt|: how far the camera
// looks down (tangent), which makes a sideways turn also roll the picture.
// |focal|: of the lens, in half widths.
struct Turned {
    double x = 0.0, y = 0.0, tilt = 0.0, focal = 1.0;
};

// Row by row: from a position in the turned picture to the one before, in half
// widths from the centre, y down.
inline void turnBack(const Turned& by, float out[9]) {
    const double level = 1.0 / std::sqrt(1.0 + by.tilt * by.tilt);
    const double w[3] = {-by.y / by.focal, by.x / by.focal * level, by.x / by.focal * level * by.tilt};
    const double angle = std::sqrt(w[0] * w[0] + w[1] * w[1] + w[2] * w[2]);
    const double s = angle > 1e-9 ? std::sin(angle) / angle : 1.0, c = angle > 1e-9 ? (1.0 - std::cos(angle)) / (angle * angle) : 0.5;
    const double cross[9] = {0.0, -w[2], w[1], w[2], 0.0, -w[0], -w[1], w[0], 0.0};
    for (int row = 0; row < 3; ++row)
        for (int column = 0; column < 3; ++column) {
            // The turn's matrix is orthonormal: turning back is its transpose.
            const double turn = (row == column ? std::cos(angle) : 0.0) + s * cross[column * 3 + row] + c * w[row] * w[column];
            out[row * 3 + column] = float(turn * (row < 2 ? by.focal : 1.0) / (column < 2 ? by.focal : 1.0));
        }
}

class Turn {
public:
    struct Seen {
        bool valid = false;
        double x = 0.0, y = 0.0, tilt = 0.0, focal = 1.0;  // as in Turned
    };

    // The turn from |before| to |after|.
    Seen between(const Small& before, const Small& after) {
        const int w = after.width, h = after.height;
        if (w < 32 || h < 16 || before.width != w || before.height != h) return {};
        still_.resize(after.pixels.size());
        Seen seen = find(before, after);
        seen.tilt = tilt();
        seen.focal = focal();
        return seen;
    }

    // In half widths; 1 (90 degrees across) until enough was seen.
    double focal() const {
        return turnWeight_ >= kKnown ? std::exp(lensSum_ / turnWeight_) : 1.0;
    }

    // Of the last turns.
    double tilt() const { return tiltWeight_ > 0.0 ? tiltSum_ / tiltWeight_ : 0.0; }

private:
    Seen find(const Small& before, const Small& after) {
        Seen seen;
        Turned by;
        float cost = 1e9f;
        const bool known = turnWeight_ >= kKnown, shape = !known || ++pairs_ % 3 == 0;
        // The tilt and the lens change little: they are looked at now and then.
        const auto attempt = [&](double tilt) {
            float c = 1e9f;
            const Turned found = search(before, after, tilt, shape, c);
            if (c >= cost) return;
            cost = c;
            by = found;
        };
        constexpr double kTilts[] = {0.0, -0.5, 0.5};
        if (known) {
            attempt(tilt());
            if (pairs_ % 6 == 0) attempt(kTilts[pairs_ / 6 % 3]);
        } else {
            for (const double tilt : kTilts) attempt(tilt);
        }
        if (cost > kUnrelated) return seen;
        if (std::fabs(by.x) > kLeastTurn && shape) {
            const double weight = by.x * by.x;
            tiltSum_ = 0.85 * tiltSum_ + weight * by.tilt;
            tiltWeight_ = 0.85 * tiltWeight_ + weight;
            lensSum_ = 0.95 * lensSum_ + weight * std::log(by.focal);
            turnWeight_ = 0.95 * turnWeight_ + weight;
        }
        if (std::hypot(by.x, by.y) > kLeastTurn) noteStill(before, after, by);
        seen.valid = true;
        seen.x = by.x;
        seen.y = by.y;
        return seen;
    }

    // |shape|: finds the tilt and the lens as well.
    Turned search(const Small& before, const Small& after, double tilt, bool shape, float& cost) {
        const int w = after.width, h = after.height, hw = w / 2, hh = h / 2, reachX = hw / 3, reachY = hh / 4;
        Turned by{0.0, 0.0, tilt, focal()};
        const double unit = 0.5 * hw / (by.focal * std::atan(1.0 / by.focal));  // unrolled pixels per half width
        unroll(before, by, unit, before_);
        unroll(after, by, unit, after_);
        float best = 1e9f;
        for (int dy = -reachY; dy <= reachY; ++dy)
            for (int dx = -reachX; dx <= reachX; ++dx) {
                // Fences and tiles match in several places: the nearest counts.
                const float c = shifted(hw, hh, dx, dy) + kNearest * std::hypot(float(dx) / float(hw), float(dy) / float(hh));
                if (c >= best) continue;
                best = c;
                by.x = dx / unit;
                by.y = dy / unit;
            }
        cost = turned(before, after, by);
        const auto attempt = [&](const Turned& other) {
            const float c = turned(before, after, other);
            if (c >= cost) return;
            cost = c;
            by = other;
        };
        for (double step = 4.0 / w, lean = 0.32; step >= 0.5 / w;) {
            const float reached = cost;
            const Turned start = by;
            for (const double by : {-step, step}) {
                attempt({start.x + by, start.y, start.tilt, start.focal});
                attempt({start.x, start.y + by, start.tilt, start.focal});
            }
            if (shape && std::fabs(start.x) > kLeastTurn)
                for (const double by : {-lean, lean}) {
                    attempt({start.x, start.y, std::clamp(start.tilt + by, -1.5, 1.5), start.focal});
                    // The lens decides how much faster the edges move than the centre.
                    attempt({start.x, start.y, start.tilt, std::clamp(start.focal * std::exp(by), 0.4, 4.0)});
                }
            if (cost < reached) continue;
            step *= 0.5;
            lean *= 0.5;
        }
        return by;
    }

    // Buttons and other things over the picture do not turn with it: pixels that
    // stay the same where the turn should have changed them are left out.
    void noteStill(const Small& before, const Small& after, const Turned& by) {
        constexpr int kSame = 4, kOther = 16;
        const int w = after.width, h = after.height;
        const float half = 0.5f * float(w), middle = 0.5f * float(h);
        float m[9];
        turnBack(by, m);
        for (int j = 0; j < h; ++j)
            for (int i = 0; i < w; ++i) {
                const size_t at = size_t(j) * size_t(w) + size_t(i);
                const int now = after.pixels[at];
                if (std::abs(before.pixels[at] - now) > kSame) {
                    still_[at] = 0;
                    continue;
                }
                const float px = (float(i) + 0.5f - half) / half, py = (float(j) + 0.5f - middle) / half;
                const float z = m[6] * px + m[7] * py + m[8];
                if (z < 0.05f) continue;
                const int u = int(std::floor((m[0] * px + m[1] * py + m[2]) / z * half + half));
                const int v = int(std::floor((m[3] * px + m[4] * py + m[5]) / z * half + middle));
                if (u < 0 || v < 0 || u >= w || v >= h) continue;
                if (std::abs(before.pixels[size_t(v) * size_t(w) + size_t(u)] - now) > kOther) still_[at] = uint8_t(std::min(still_[at] + 1, 100));
            }
    }
    bool still(size_t i) const { return still_[i] >= 3; }

    // Differences are taken relative to the detail they are found in, 0 (the same)
    // to 1: otherwise moving all detail out of the picture would match best.
    static constexpr float kUnrelated = 0.6f;
    static constexpr float kLeastDetail = 1.5f;  // a pixel, both frames together
    static constexpr int kMost = 40;  // what moves by itself or stands still counts at most this
    static constexpr float kNearest = 0.15f;
    static constexpr double kLeastTurn = 0.03;  // to tell the lens and the tilt from
    static constexpr double kKnown = 4.0 * kLeastTurn * kLeastTurn;

    // The picture unrolled from an upright cylinder around the camera, at half
    // the size: turning sideways moves all of it by the same distance.
    struct Unrolled {
        std::vector<uint8_t> pixels;
        std::vector<uint32_t> detail;  // summed over the rectangle above and left
        int mean = 0;
    };

    static int detailOf(int value, int mean) { return std::min(std::abs(value - mean), kMost); }

    void unroll(const Small& from, const Turned& camera, double unit, Unrolled& to) const {
        const int w = from.width / 2, h = from.height / 2;
        const double half = 0.5 * from.width, middle = 0.5 * from.height, level = 1.0 / std::sqrt(1.0 + camera.tilt * camera.tilt);
        to.pixels.resize(size_t(w) * size_t(h));
        to.detail.assign(size_t(w + 1) * size_t(h + 1), 0);
        uint32_t sum = 0, seen = 0;
        left_.assign(to.pixels.size(), 0);
        for (int x = 0; x < w; ++x) {
            const double angle = (x + 0.5 - 0.5 * w) / unit / camera.focal, side = std::sin(angle), ahead = std::cos(angle);
            for (int y = 0; y < h; ++y) {
                const double down = camera.tilt + (y + 0.5 - 0.5 * h) / unit / camera.focal / (level * level);
                const double depth = down * camera.tilt * level + ahead * level;  // times the lens: from the camera
                const double scale = depth > 0.05 ? camera.focal / depth * half : 0.0;
                const int column = std::clamp(int(side * scale + half), 1, from.width - 1);
                const int row = std::clamp(int((down * level - ahead * camera.tilt * level) * scale + middle), 1, from.height - 1);
                const uint8_t* p = &from.pixels[size_t(row) * size_t(from.width) + size_t(column)];
                const size_t at = size_t(y) * size_t(w) + size_t(x);
                if ((left_[at] = still(size_t(p - from.pixels.data())))) continue;
                sum += to.pixels[at] = uint8_t((p[0] + p[-1] + p[-from.width] + p[-from.width - 1] + 2) / 4);
                ++seen;
            }
        }
        to.mean = int(sum / std::max(seen, 1u));
        for (size_t i = 0; i < left_.size(); ++i)
            if (left_[i]) to.pixels[i] = uint8_t(to.mean);
        for (int y = 0; y < h; ++y) {
            uint32_t row = 0;
            for (int x = 0; x < w; ++x) {
                row += uint32_t(detailOf(to.pixels[size_t(y) * size_t(w) + size_t(x)], to.mean));
                to.detail[size_t(y + 1) * size_t(w + 1) + size_t(x + 1)] = to.detail[size_t(y) * size_t(w + 1) + size_t(x + 1)] + row;
            }
        }
    }
    static uint32_t detailIn(const Unrolled& picture, int w, int x0, int y0, int x1, int y1) {
        const auto at = [&](int x, int y) { return picture.detail[size_t(y) * size_t(w + 1) + size_t(x)]; };
        return at(x1, y1) - at(x0, y1) - at(x1, y0) + at(x0, y0);
    }

    // The difference with the picture moved by whole pixels; every other row.
    float shifted(int w, int h, int dx, int dy) const {
        const int x0 = std::max(0, dx), x1 = std::min(w, w + dx), y0 = std::max(0, dy), y1 = std::min(h, h + dy);
        const float detail = float(detailIn(after_, w, x0, y0, x1, y1) + detailIn(before_, w, x0 - dx, y0 - dy, x1 - dx, y1 - dy));
        if (detail < kLeastDetail * float((x1 - x0) * (y1 - y0))) return 1e9f;
        uint32_t sum = 0;
        for (int y = y0; y < y1; y += 2) {
            const uint8_t* a = &after_.pixels[size_t(y) * size_t(w)];
            const uint8_t* b = &before_.pixels[size_t(y - dy) * size_t(w)];
            for (int x = x0; x < x1; ++x) {
                const uint8_t p = a[x], q = b[x - dx];
                sum += std::min(uint8_t(std::max(p, q) - std::min(p, q)), uint8_t(kMost));
            }
        }
        return 2.f * float(sum) / detail;
    }

    // The difference with the picture turned.
    float turned(const Small& before, const Small& after, const Turned& by) const {
        const int w = after.width, h = after.height;
        const float half = 0.5f * float(w), middle = 0.5f * float(h);
        float m[9];
        turnBack(by, m);
        float sum = 0.f;
        int detail = 0, count = 0;
        for (int j = 1; j < h; j += 2) {
            const float py = (float(j) + 0.5f - middle) / half;
            for (int i = 1; i < w; i += 2) {
                const float px = (float(i) + 0.5f - half) / half;
                const float z = m[6] * px + m[7] * py + m[8];
                if (z < 0.05f) continue;
                const float u = (m[0] * px + m[1] * py + m[2]) / z * half + half - 0.5f;
                const float v = (m[3] * px + m[4] * py + m[5]) / z * half + middle - 0.5f;
                if (!(u >= 0.f && v >= 0.f && u < float(w - 1) && v < float(h - 1))) continue;
                const int ui = int(u), vi = int(v);
                const size_t from = size_t(vi) * size_t(w) + size_t(ui), to = size_t(j) * size_t(w) + size_t(i);
                ++count;
                if (still(to) || still(from)) continue;
                const float fu = u - float(ui), fv = v - float(vi);
                const uint8_t* p = &before.pixels[from];
                const float top = float(p[0]) + fu * float(p[1] - p[0]);
                const float bottom = float(p[w]) + fu * float(p[w + 1] - p[w]);
                const int now = after.pixels[to];
                sum += std::min(std::fabs(top + fv * (bottom - top) - float(now)), float(kMost));
                detail += detailOf(now, after_.mean) + detailOf(p[0], before_.mean);
            }
        }
        // A quarter of the pixels is looked at.
        return count * 10 > w * h && float(detail) >= kLeastDetail * float(count) ? sum / float(detail) : 1e9f;
    }

    Unrolled before_, after_;
    std::vector<uint8_t> still_;         // in how many turns each pixel of the copy stood still
    mutable std::vector<uint8_t> left_;  // unroll: pixels left out
    int pairs_ = 0;
    double tiltSum_ = 0.0, tiltWeight_ = 0.0, lensSum_ = 0.0, turnWeight_ = 0.0;
};

}  // namespace fgv2
