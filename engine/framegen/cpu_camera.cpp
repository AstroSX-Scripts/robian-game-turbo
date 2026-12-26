// The CPU motion search: the camera model fit (kCamera) and the motion statistics (kStats).
#include "cpu_util.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <pthread.h>
#include <sys/resource.h>

namespace framegen {
#if defined(__aarch64__)
namespace {
struct Map {
    float m[3][3];  // rows
};
bool mapPoint(const Map& h, float x, float y, float least, float& outX, float& outY) {
    const float z = h.m[2][0] * x + h.m[2][1] * y + h.m[2][2], d = std::max(z, least);
    outX = (h.m[0][0] * x + h.m[0][1] * y + h.m[0][2]) / d;
    outY = (h.m[1][0] * x + h.m[1][1] * y + h.m[1][2]) / d;
    return z > least;
}
}  // namespace

// kCamera.
void CpuMotion::fitCamera() {
    const Field& field = smooth_[0];
    const float s = 0.5f * float(fullWidth_), cx = 0.5f * float(fullWidth_), cy = 0.5f * float(fullHeight_);
    struct Sample {
        float x, y, u, v, moved;
        bool good, in;
    } samples[256];
    for (int i = 0; i < 256; ++i) {
        const int bx = std::clamp(int((float(i % 16) + 0.5f) * float(field.width) / 16.f), 0, field.width - 1);
        const int by = std::clamp(int((float(i / 16) + 0.5f) * float(field.height) / 16.f), 0, field.height - 1);
        const Vector v = field.row(by)[bx];
        const float x = float(bx * 8 + 4) * 2.f, y = float(by * 8 + 4) * 2.f, vx = float(v.x) * (2.f / kSub),
                    vy = float(v.y) * (2.f / kSub);
        const bool good = field.mark(by)[bx] && float(field.cost(by)[bx]) <= kCameraMaxCost * 64.f;
        samples[i] = {(x - cx) / s, (y - cy) / s, (x + vx - cx) / s, (y + vy - cy) / s, length(vx, vy), good, good};
    }
    Map h{{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}}};
    int inliers = 0;
    for (int round = 0; round < 4; ++round) {
        double matrix[8][9] = {};
        for (const Sample& q : samples) {
            if (!q.in) continue;
            const double rows[2][6] = {{q.x, q.y, 1, -q.x * q.u, -q.y * q.u, q.u - q.x},
                                       {q.x, q.y, 1, -q.x * q.v, -q.y * q.v, q.v - q.y}};
            static constexpr int kColumn[2][6] = {{0, 1, 2, 6, 7, 8}, {3, 4, 5, 6, 7, 8}};
            for (int e = 0; e < 2; ++e)
                for (int r = 0; r < 5; ++r)
                    for (int k = r; k < 6; ++k) matrix[kColumn[e][r]][kColumn[e][k]] += rows[e][r] * rows[e][k];
        }
        double trace = 0;
        for (int r = 0; r < 8; ++r) trace += matrix[r][r];
        for (int r = 0; r < 8; ++r) {
            for (int k = 0; k < r; ++k) matrix[r][k] = matrix[k][r];
            matrix[r][r] += 1e-3 * trace / 8.0 + 1e-6;
        }
        for (int col = 0; col < 8; ++col) {
            int pivot = col;
            for (int r = col + 1; r < 8; ++r)
                if (std::fabs(matrix[r][col]) > std::fabs(matrix[pivot][col])) pivot = r;
            if (pivot != col) std::swap(matrix[pivot], matrix[col]);
            const double d = std::fabs(matrix[col][col]) < 1e-12 ? 1e-12 : matrix[col][col];
            for (int r = 0; r < 8; ++r) {
                if (r == col) continue;
                const double f = matrix[r][col] / d;
                for (int k = col; k < 9; ++k) matrix[r][k] -= f * matrix[col][k];
            }
        }
        double e[8];
        for (int r = 0; r < 8; ++r) e[r] = matrix[r][8] / (std::fabs(matrix[r][r]) < 1e-12 ? 1e-12 : matrix[r][r]);
        h = {{{float(1 + e[0]), float(e[1]), float(e[2])},
              {float(e[3]), float(1 + e[4]), float(e[5])},
              {float(e[6]), float(e[7]), 1.f}}};
        inliers = 0;
        const float tolerance = round == 0 ? 24.f : round == 1 ? 10.f : round == 2 ? 5.f : 3.f;
        for (Sample& q : samples) {
            float x, y;
            mapPoint(h, q.x, q.y, 1e-3f, x, y);
            q.in = q.good && length(x - q.u, y - q.v) * s <= tolerance + 0.04f * q.moved;
            inliers += q.in;
        }
    }
    // The nearest rotation, kept when it explains almost as many samples.
    float r0[3] = {h.m[0][0], h.m[0][1], h.m[0][2]}, r1[3] = {h.m[1][0], h.m[1][1], h.m[1][2]};
    const auto normalize = [](float* v) {
        const float n = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
        for (int i = 0; i < 3; ++i) v[i] /= n;
    };
    normalize(r0);
    const float along = r1[0] * r0[0] + r1[1] * r0[1] + r1[2] * r0[2];
    for (int i = 0; i < 3; ++i) r1[i] -= along * r0[i];
    normalize(r1);
    const Map rotation{{{r0[0], r0[1], r0[2]},
                        {r1[0], r1[1], r1[2]},
                        {r0[1] * r1[2] - r0[2] * r1[1], r0[2] * r1[0] - r0[0] * r1[2], r0[0] * r1[1] - r0[1] * r1[0]}}};
    int rotated = 0;
    for (const Sample& q : samples) {
        float x, y;
        mapPoint(rotation, q.x, q.y, 1e-3f, x, y);
        rotated += q.good && length(x - q.u, y - q.v) * s <= 3.f + 0.04f * q.moved;
    }
    const bool turns = rotated >= kCameraMinInliers && rotated * 5 >= inliers * 4;
    const Map& chosen = turns ? rotation : h;
    bool valid = std::max(inliers, rotated) >= kCameraMinInliers;
    for (int i = 0; i < 4 && valid; ++i) {
        const float px = i % 2 == 0 ? -1.f : 1.f, py = (i < 2 ? -1.f : 1.f) * cy / s;
        float x, y;
        valid = mapPoint(chosen, px, py, 0.1f, x, y) && length(x - px, y - py) < 6.f;
    }
    // The inverse, scaled to 1 in its last corner.
    const auto& m = chosen.m;
    const auto minor = [&](int a, int b, int c, int d) {
        return double(m[a][b]) * m[c][d] - double(m[a][d]) * m[c][b];
    };
    const double back[3][3] = {{minor(1, 1, 2, 2), -minor(0, 1, 2, 2), minor(0, 1, 1, 2)},
                               {-minor(1, 0, 2, 2), minor(0, 0, 2, 2), -minor(0, 0, 1, 2)},
                               {minor(1, 0, 2, 1), -minor(0, 0, 2, 1), minor(0, 0, 1, 1)}};
    const double last = std::fabs(back[2][2]) < 1e-12 ? 1e-12 : back[2][2];
    for (int r = 0; r < 3; ++r) {
        for (int k = 0; k < 3; ++k) {
            result_.camera[r][k] = m[r][k];
            result_.camera[3 + r][k] = float(back[r][k] / last);
        }
    }
    result_.camera[6][0] = valid ? 1.f : 0.f;
    result_.camera[6][1] = float(std::max(inliers, rotated)) / 256.f;
    result_.camera[6][2] = turns ? 1.f : 0.f;
}

// kStats.
void CpuMotion::measure() {
    const Field &f = smooth_[0], &b = smooth_[1];
    const int count = f.width * f.height;
    int bad = 0, agreed = 0;
    float moved = 0.f;
    const float32x4_t most = vdupq_n_f32(64.f * kSub);
    for (int y = 0; y < f.height; ++y) {
        const uint16_t *costF = f.cost(y), *costB = b.cost(y);
        const uint8_t *markF = f.mark(y), *markB = b.mark(y);
        for (int x = 0; x < f.width; ++x) {
            bad += std::min(costF[x], costB[x]) > int(kSceneCutCost * 64.f);
            agreed += (markF[x] & 1) + (markB[x] & 1);
        }
        const Vector* motions = f.row(y);
        float32x4_t line = vdupq_n_f32(0.f);
        int x = 0;
        for (; x + 4 <= f.width; x += 4) {
            const int16x4x2_t v = vld2_s16(&motions[x].x);
            const float32x4_t square = vcvtq_f32_s32(vmlal_s16(vmull_s16(v.val[0], v.val[0]), v.val[1], v.val[1]));
            line = vaddq_f32(line, vminq_f32(vsqrtq_f32(square), most));
        }
        moved += vaddvq_f32(line);
        for (; x < f.width; ++x) moved += std::min(length(motions[x].x, motions[x].y), 64.f * kSub);
    }
    int16_t xs[256], ys[256];
    for (int i = 0; i < 256; ++i) {
        const int bx = std::clamp(int((float(i % 16) + 0.5f) * float(f.width) / 16.f), 0, f.width - 1);
        const int by = std::clamp(int((float(i / 16) + 0.5f) * float(f.height) / 16.f), 0, f.height - 1);
        xs[i] = f.row(by)[bx].x;
        ys[i] = f.row(by)[bx].y;
    }
    int best = 0;
    uint32_t closest = ~0u;
    for (int i = 0; i < 256; ++i) {
        const int16x8_t x = vdupq_n_s16(xs[i]), y = vdupq_n_s16(ys[i]);
        uint32x4_t sum = vdupq_n_u32(0);
        for (int j = 0; j < 256; j += 8) {
            sum = vpadalq_u16(sum, vreinterpretq_u16_s16(vabdq_s16(x, vld1q_s16(xs + j))));
            sum = vpadalq_u16(sum, vreinterpretq_u16_s16(vabdq_s16(y, vld1q_s16(ys + j))));
        }
        const uint32_t distance = vaddvq_u32(sum);
        if (distance < closest) {
            closest = distance;
            best = i;
        }
    }
    const float badShare = float(bad) / float(count), agreedShare = float(agreed) / float(2 * count);
    const bool cut = badShare > kSceneCutFraction || (badShare > kLostFraction && agreedShare < kConfirmed);
    float motion = moved / float(count * kSub);
    if (motion > 4.f * std::fabs(result_.stats[3])) motion = -motion;
    result_.stats[0] = cut ? 1.f : 0.f;
    result_.stats[1] = float(xs[best]) / kSub;
    result_.stats[2] = float(ys[best]) / kSub;
    result_.stats[3] = motion;
}
#endif
}  // namespace framegen
