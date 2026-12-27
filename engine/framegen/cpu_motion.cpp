// The motion search and what follows it (kFade to kStaticTiles of shaders.h) on
// the CPU's vector units. This file: the frame planes, the pyramid, the fade
// match, the block search with its median and cross-check, and analyze(), which
// runs every step.
#include "cpu_util.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <pthread.h>
#include <sys/resource.h>

namespace framegen {
#if defined(__aarch64__)
namespace cpu_util {
// The same for a place between pixels: |x|, |y| in steps of 1 / kSub.
int differenceBetween(const uint8_t* own, int ownStride, const uint8_t* at, int stride, int x, int y) {
    const uint8x8_t x1 = vdup_n_u8(uint8_t(x)), x0 = vdup_n_u8(uint8_t(kSub - x));
    const uint8x8_t y1 = vdup_n_u8(uint8_t(y)), y0 = vdup_n_u8(uint8_t(kSub - y));
    const auto line = [&](const uint8_t* p) {
        return vrshrn_n_u16(vmlal_u8(vmull_u8(vld1_u8(p), x0), vld1_u8(p + 1), x1), 5);
    };
    uint8x8_t above = line(at);
    uint16x8_t sum = vdupq_n_u16(0);
    for (int row = 0; row < 8; ++row) {
        const uint8x8_t below = line(at + (row + 1) * stride);
        sum = vabal_u8(sum, vrshrn_n_u16(vmlal_u8(vmull_u8(above, y0), below, y1), 5), vld1_u8(own + row * ownStride));
        above = below;
    }
    return int(vaddlvq_u16(sum));
}
}  // namespace cpu_util

void CpuMotion::Plane::size(int w, int h) {
    width = w;
    height = h;
    stride = (w + 2 * kPad + 63) / 64 * 64;
    bytes.assign(size_t(stride) * size_t(h + 2 * kPad), 0);
}

void CpuMotion::Plane::padSides(int fromRow, int toRow) {
    for (int y = fromRow; y < toRow; ++y) {
        uint8_t* line = row(y);
        std::memset(line - kPad, line[0], kPad);
        std::memset(line + width, line[width - 1], size_t(stride - kPad - width));
    }
}

void CpuMotion::Plane::padEnds() {
    for (int y = 1; y <= kPad; ++y) {
        std::memcpy(row(-y) - kPad, row(0) - kPad, size_t(stride));
        std::memcpy(row(height - 1 + y) - kPad, row(height - 1) - kPad, size_t(stride));
    }
}

void CpuMotion::Field::size(int w, int h) {
    width = w;
    height = h;
    stride = w + 2 * kBorder + 16;
    const size_t cells = size_t(stride) * size_t(h + 2 * kBorder);
    motions.assign(cells, {0, 0});
    costs.assign(cells, 0);
    marks.assign(cells, 0);
}

void CpuMotion::Field::extend() {
    for (int y = 0; y < height; ++y) {
        Vector* line = row(y);
        for (int x = 1; x <= kBorder; ++x) {
            line[-x] = line[0];
            line[width - 1 + x] = line[width - 1];
        }
    }
    for (int y = 1; y <= kBorder; ++y) {
        std::memcpy(row(-y) - kBorder, row(0) - kBorder, size_t(width + 2 * kBorder) * sizeof(Vector));
        std::memcpy(row(height - 1 + y) - kBorder, row(height - 1) - kBorder,
                    size_t(width + 2 * kBorder) * sizeof(Vector));
    }
}

void CpuMotion::Field::extendMarks() {
    for (int y = 0; y < height; ++y) {
        uint8_t* line = mark(y);
        for (int x = 1; x <= kBorder; ++x) {
            line[-x] = line[0];
            line[width - 1 + x] = line[width - 1];
        }
    }
    for (int y = 1; y <= kBorder; ++y) {
        std::memcpy(mark(-y) - kBorder, mark(0) - kBorder, size_t(width + 2 * kBorder));
        std::memcpy(mark(height - 1 + y) - kBorder, mark(height - 1) - kBorder, size_t(width + 2 * kBorder));
    }
}

void CpuMotion::resize(int width, int height) {
    fullWidth_ = width;
    fullHeight_ = height;
    levels_ = 0;
    result_ = {};
    const int width0 = std::max(1, width / 2), height0 = std::max(1, height / 2);
    if (width0 < 16 || height0 < 16) return;
    levels_ = 1;
    while (levels_ < kMaxLevels && (width0 >> levels_) >= 32 && (height0 >> levels_) >= 32) ++levels_;
    for (int level = 0; level < levels_; ++level) {
        width_[level] = std::max(1, width0 >> level);
        height_[level] = std::max(1, height0 >> level);
        gridWidth_[level] = groups(width_[level], 8);
        gridHeight_[level] = groups(height_[level], 8);
        for (Frame& frame : frame_) frame.level[level].size(width_[level], height_[level]);
        fadedFrame_.level[level].size(width_[level], height_[level]);
        for (auto& field : field_) field[level].size(gridWidth_[level], gridHeight_[level]);
    }
    for (Field& field : smooth_) field.size(gridWidth_[0], gridHeight_[0]);
    const size_t halves = size_t(gridWidth_[0] * gridHeight_[0]) * 4;
    result_.forward.assign(halves, 0);
    result_.backward.assign(halves, 0);
    result_.still.assign(halves, 0);
}

void CpuMotion::take(int index, const uint8_t* luma, int stride, Crew& crew) {
    if (!levels_) return;
    Frame& frame = frame_[index];
    Plane& plane = frame.level[0];
    constexpr int kRows = 64;
    crew.run(groups(plane.height, kRows), [&](int part) {
        const int from = part * kRows, to = std::min(plane.height, from + kRows);
        for (int y = from; y < to; ++y)
            std::memcpy(plane.row(y), luma + size_t(y) * size_t(stride), size_t(plane.width));
        plane.padSides(from, to);
        if (levels_ > 1) downsample(frame, 1, from / 2, std::min(height_[1], to / 2));
    });
    plane.padEnds();
    pyramid(frame);
}

// Rows |fromRow| to |toRow| of |level|, each pixel the mean of four.
void CpuMotion::downsample(Frame& frame, int level, int fromRow, int toRow) {
    const Plane& from = frame.level[level - 1];
    Plane& to = frame.level[level];
    for (int y = fromRow; y < toRow; ++y) {
        const uint8_t *a = from.row(2 * y), *b = from.row(2 * y + 1);
        uint8_t* out = to.row(y);
        for (int x = 0; x < to.width; x += 16) {
            const uint16x8_t low = vpadalq_u8(vpaddlq_u8(vld1q_u8(a + 2 * x)), vld1q_u8(b + 2 * x));
            const uint16x8_t high = vpadalq_u8(vpaddlq_u8(vld1q_u8(a + 2 * x + 16)), vld1q_u8(b + 2 * x + 16));
            vst1q_u8(out + x, vcombine_u8(vrshrn_n_u16(low, 2), vrshrn_n_u16(high, 2)));
        }
    }
    to.padSides(fromRow, toRow);
}

// The levels above the first, which take() has made.
void CpuMotion::pyramid(Frame& frame) {
    if (levels_ > 1) frame.level[1].padEnds();
    for (int level = 2; level < levels_; ++level) {
        downsample(frame, level, 0, height_[level]);
        frame.level[level].padEnds();
    }
}

void CpuMotion::matchFade() {
    result_.faded = false;
    result_.gain = 1.f;
    result_.offset = 0.f;
    const int level = std::min(3, levels_ - 1);
    const Plane &a = frame_[before_].level[level], &b = frame_[after_].level[level];
    uint32_t before[256] = {}, after[256] = {};
    for (int y = 0; y < a.height; ++y) {
        const uint8_t *p = a.row(y), *q = b.row(y);
        for (int x = 0; x < a.width; ++x) {
            ++before[p[x]];
            ++after[q[x]];
        }
    }
    const float total = float(a.width * a.height);
    uint64_t sumA = 0, sumB = 0, squareA = 0, squareB = 0;
    for (uint64_t i = 0; i < 256; ++i) {
        sumA += before[i] * i;
        sumB += after[i] * i;
        squareA += before[i] * i * i;
        squareB += after[i] * i * i;
    }
    const double meanA = double(sumA) / total, meanB = double(sumB) / total;
    const float spreadA = float(std::sqrt(std::max(double(squareA) / total - meanA * meanA, 0.0)));
    const float spreadB = float(std::sqrt(std::max(double(squareB) / total - meanB * meanB, 0.0)));
    const float gain = spreadA > 1.f ? std::clamp(spreadB / spreadA, 0.1f, 10.f) : 1.f;
    const float offset = float(meanB) - gain * float(meanA);
    uint8_t table[256];
    for (int i = 0; i < 256; ++i) table[i] = uint8_t(std::clamp(int(float(i) * gain + offset + 0.5f), 0, 255));
    float plain = 0.f, matched = 0.f;
    int countA = 0, countB = 0, countFaded = 0, from = 0;
    for (int i = 0; i < 256; ++i) {
        countA += int(before[i]);
        countB += int(after[i]);
        for (; from < 256 && table[from] <= i; ++from) countFaded += int(before[from]);
        plain += float(std::abs(countA - countB));
        matched += float(std::abs(countFaded - countB));
    }
    if (!(plain > kFadeMinDistance * total && matched * 4.f < plain)) return;
    result_.gain = gain;
    result_.offset = offset / 255.f;
    const Plane& whole = frame_[before_].level[0];
    Plane& out = fadedFrame_.level[0];
    for (int y = 0; y < whole.height; ++y) {
        const uint8_t* p = whole.row(y);
        uint8_t* q = out.row(y);
        for (int x = 0; x < whole.width; ++x) q[x] = table[p[x]];
    }
    out.padSides(0, out.height);
    out.padEnds();
    if (levels_ > 1) downsample(fadedFrame_, 1, 0, height_[1]);
    pyramid(fadedFrame_);
    result_.faded = true;
}

// Where the camera of the pair before moves each block of a row, in whole pixels
// of the level.
void CpuMotion::cameraRow(bool forward, int level, int row, Vector* out) const {
    const int width = gridWidth_[level];
    if (result_.camera[6][0] <= 0.5f) {
        std::memset(out, 0, size_t(width) * sizeof(Vector));
        return;
    }
    const float (*m)[4] = result_.camera + (forward ? 0 : 3);
    const float s = 0.5f * float(fullWidth_), cy = 0.5f * float(fullHeight_), pixel = float(2 << level);
    const float py = ((float(row * 8) + 4.f) * pixel - cy) / s;
    const float32x4_t rest[3] = {vdupq_n_f32(m[0][1] * py + m[0][2]), vdupq_n_f32(m[1][1] * py + m[1][2]),
                                 vdupq_n_f32(m[2][1] * py + m[2][2])};
    // In level pixels, clear of what 16 bits hold.
    const float32x4_t scale = vdupq_n_f32(s / pixel), limit = vdupq_n_f32(4000.f), lowest = vdupq_n_f32(0.05f);
    const float first[4] = {0.f, 1.f, 2.f, 3.f};
    float32x4_t index = vld1q_f32(first);
    for (int x = 0; x < width; x += 4, index = vaddq_f32(index, vdupq_n_f32(4.f))) {
        const float32x4_t px = vsubq_f32(
            vdivq_f32(vmulq_n_f32(vmlaq_n_f32(vdupq_n_f32(4.f), index, 8.f), pixel), vdupq_n_f32(s)), vdupq_n_f32(1.f));
        const float32x4_t qx = vmlaq_n_f32(rest[0], px, m[0][0]), qy = vmlaq_n_f32(rest[1], px, m[1][0]),
                          qz = vmlaq_n_f32(rest[2], px, m[2][0]);
        const uint32x4_t ahead = vcgtq_f32(qz, lowest);
        const float32x4_t vx = vmulq_f32(vsubq_f32(vdivq_f32(qx, qz), px), scale),
                          vy = vmulq_f32(vsubq_f32(vdivq_f32(qy, qz), vdupq_n_f32(py)), scale);
        const auto whole = [&](float32x4_t v) {
            const float32x4_t bounded = vminq_f32(vmaxq_f32(v, vnegq_f32(limit)), limit);
            return vmovn_s32(
                vandq_s32(vcvtmq_s32_f32(vaddq_f32(bounded, vdupq_n_f32(0.5f))), vreinterpretq_s32_u32(ahead)));
        };
        int16x4x2_t v{{whole(vx), whole(vy)}};
        if (x + 4 <= width) {
            vst2_s16(&out[x].x, v);
        } else {
            Vector four[4];
            vst2_s16(&four[0].x, v);
            std::memcpy(out + x, four, size_t(width - x) * sizeof(Vector));
        }
    }
}

// The coarsest level: every place within kTopRadius of no motion, or of the last
// pair's camera where that matches twice as well. A place is left out when the
// blocks' sums alone tell that it cannot win.
void CpuMotion::searchTop(bool forward, int level) {
    const Plane& source = (forward ? first() : second()).level[level];
    const Plane& target = (forward ? second() : first()).level[level];
    Field& out = field_[forward ? 0 : 1][level];
    // Sums of every 8x8 block that starts from -8 to the picture's size.
    const int sumWidth = target.width + 9, sumHeight = target.height + 9, sumStride = sumWidth + 16;
    thread_local std::vector<uint16_t> sums, lines;
    sums.assign(size_t(sumStride * sumHeight), 0);
    lines.assign(size_t(sumStride) * size_t(sumHeight + 7), 0);
    for (int y = 0; y < sumHeight + 7; ++y) {
        const uint8_t* p = target.row(y - 8) - 8;
        for (int x = 0; x < sumWidth; x += 8) {
            uint16x8_t sum = vmovl_u8(vld1_u8(p + x));
            for (int i = 1; i < 8; ++i) sum = vaddw_u8(sum, vld1_u8(p + x + i));
            vst1q_u16(&lines[size_t(y * sumStride + x)], sum);
        }
    }
    for (int y = 0; y < sumHeight; ++y) {
        for (int x = 0; x < sumWidth; x += 8) {
            uint16x8_t sum = vld1q_u16(&lines[size_t(y * sumStride + x)]);
            for (int i = 1; i < 8; ++i) sum = vaddq_u16(sum, vld1q_u16(&lines[size_t((y + i) * sumStride + x)]));
            vst1q_u16(&sums[size_t(y * sumStride + x)], sum);
        }
    }
    std::vector<Vector> camera(size_t(out.width));
    for (int by = 0; by < out.height; ++by) {
        cameraRow(forward, level, by, camera.data());
        for (int bx = 0; bx < out.width; ++bx) {
            const int x0 = bx * 8, y0 = by * 8;
            const Block own = load(source.row(y0) + x0, source.stride);
            uint16x8_t ownSums = vpaddlq_u8(own.rows[0]);
            for (int i = 1; i < 4; ++i) ownSums = vpadalq_u8(ownSums, own.rows[i]);
            const int ownSum = int(vaddlvq_u16(ownSums));
            const auto placeX = [&](int x) { return std::clamp(x0 + x, -8, target.width); };
            const auto placeY = [&](int y) { return std::clamp(y0 + y, -8, target.height); };
            const auto cost = [&](int x, int y) {
                return difference(own, target.row(placeY(y)) + placeX(x), target.stride);
            };
            Vector center{0, 0};
            int bestCost = cost(0, 0);
            if (bitsOf(&camera[size_t(bx)]) != 0) {
                const int moved = cost(camera[size_t(bx)].x, camera[size_t(bx)].y);
                if (moved * 2 < bestCost) {
                    center = camera[size_t(bx)];
                    bestCost = moved;
                }
            }
            Vector best = center;
            int bestScore = bestCost;
            for (int i = 1; i <= 2 * kTopRadius + 1; ++i) {
                const int dy = i % 2 ? i / 2 : -(i / 2);  // from the middle row outwards
                const int down = kLambda * std::abs(dy);
                if (down >= bestScore) break;
                const uint16_t* line = &sums[size_t((placeY(center.y + dy) + 8) * sumStride + 8)];
                const uint8_t* row = target.row(placeY(center.y + dy));
                for (int dx = -kTopRadius; dx <= kTopRadius; ++dx) {
                    const int x = placeX(center.x + dx), penalty = down + kLambda * std::abs(dx);
                    if (std::abs(ownSum - int(line[x])) + penalty >= bestScore) continue;
                    const int c = difference(own, row + x, target.stride);
                    if (c + penalty >= bestScore) continue;
                    bestScore = c + penalty;
                    bestCost = c;
                    best = {int16_t(center.x + dx), int16_t(center.y + dy)};
                }
            }
            const int unit = level == 0 ? kSub : 1;
            out.row(by)[bx] = {int16_t(best.x * unit), int16_t(best.y * unit)};
            out.cost(by)[bx] = uint16_t(bestCost);
        }
    }
    out.extend();
}

// A finer level: the motions found around a block on the level above, no motion
// and the last pair's camera, then step by step to where no neighbour is better.
template <bool kFinest>
void CpuMotion::refine(bool forward, int level, int fromRow, int toRow) {
    const Plane& source = (forward ? first() : second()).level[level];
    const Plane& target = (forward ? second() : first()).level[level];
    const Field& above = field_[forward ? 0 : 1][level + 1];
    Field& out = field_[forward ? 0 : 1][level];
    const int width = out.width, stride = target.stride;
    std::vector<Vector> camera(size_t(width) + 4);
    std::vector<uint32_t> alike(size_t(above.width) + 4);
    for (int by = fromRow; by < toRow; ++by) {
        cameraRow(forward, level, by, camera.data());
        const int py = by / 2, sy = (by & 1) * 2 - 1;
        const auto cells = [&](int y) {
            return reinterpret_cast<const uint32_t*>(above.row(std::clamp(y, -Field::kBorder, above.height + 1)));
        };
        const uint32_t* line[5] = {cells(py - 2), cells(py - 1), cells(py), cells(py + 1), cells(py + 2)};
        // Zero where all that a block takes from the level above is one motion.
        for (int x = 0; x < above.width; ++x) {
            const uint32_t own = line[2][x];
            uint32_t other = (line[0][x] ^ own) | (line[4][x] ^ own) | (line[2][x - 2] ^ own) | (line[2][x + 2] ^ own) |
                             (line[2][x - 1] ^ own) | (line[2][x + 1] ^ own);
            for (int row = 1; row <= 3; row += 2)
                other |= (line[row][x - 1] ^ own) | (line[row][x] ^ own) | (line[row][x + 1] ^ own);
            alike[size_t(x)] = other;
        }
        Vector* motions = out.row(by);
        uint16_t* costs = out.cost(by);
        for (int bx = 0; bx < width; ++bx) {
            const int px = bx / 2, sx = (bx & 1) * 2 - 1;
            const Block own = load(source.row(by * 8) + bx * 8, source.stride);
            const uint8_t* base = target.row(by * 8) + bx * 8;
            const int lowX = -8 - bx * 8, highX = target.width - bx * 8, lowY = -8 - by * 8,
                      highY = target.height - by * 8;
            const auto cost = [&](int x, int y) {
                return difference(own, base + std::clamp(y, lowY, highY) * stride + std::clamp(x, lowX, highX), stride);
            };
            const auto twice = [&](int row, int x) {
                Vector v;
                std::memcpy(&v, &line[row][x], sizeof(v));
                return Vector{int16_t(2 * v.x), int16_t(2 * v.y)};
            };
            const Vector prediction = twice(2, px);
            Vector best = prediction;
            int bestCost = cost(best.x, best.y), bestScore = bestCost;
            const auto penaltyOf = [&](int x, int y) {
                return kLambda * (std::abs(x - prediction.x) + std::abs(y - prediction.y));
            };
            const auto consider = [&](Vector v) {
                const int penalty = penaltyOf(v.x, v.y);
                if (penalty >= bestScore || bitsOf(&v) == bitsOf(&best) || penalty == 0) return;
                const int c = cost(v.x, v.y);
                if (c + penalty >= bestScore) return;
                bestScore = c + penalty;
                bestCost = c;
                best = v;
            };
            if (alike[size_t(px)]) {
                consider(twice(2, px + sx));
                consider(twice(2 + sy, px));
                consider(twice(2 + sy, px + sx));
                consider({0, 0});
                consider(camera[size_t(bx)]);
                consider(twice(2, px - sx));
                consider(twice(2 - sy, px));
                consider(twice(2, px + 2));
                consider(twice(2, px - 2));
                consider(twice(4, px));
                consider(twice(0, px));
            } else {
                consider({0, 0});
                consider(camera[size_t(bx)]);
            }
            int around[4] = {-1, -1, -1, -1};  // left, right, up, down
            static constexpr int kX[4] = {-1, 1, 0, 0}, kY[4] = {0, 0, -1, 1};
            for (int step = 0; bestCost > 0; ++step) {
                int to = -1, toScore = bestScore;
                for (int i = 0; i < 4; ++i) {
                    if (around[i] < 0) around[i] = cost(best.x + kX[i], best.y + kY[i]);
                    const int score = around[i] + penaltyOf(best.x + kX[i], best.y + kY[i]);
                    if (score < toScore) {
                        toScore = score;
                        to = i;
                    }
                }
                if (to < 0 || step == kSteps) break;
                const int back = bestCost;
                best = {int16_t(best.x + kX[to]), int16_t(best.y + kY[to])};
                bestScore = toScore;
                bestCost = around[to];
                for (int& c : around) c = -1;
                around[to ^ 1] = back;
            }
            costs[bx] = uint16_t(bestCost);
            if (!kFinest) {
                motions[bx] = best;
                continue;
            }
            const auto between = [&](int before, int after) {
                if (bestCost == 0) return 0;
                const int bend = before - 2 * bestCost + after;
                return bend > 0 ? std::clamp((before - after) * (kSub / 2) / bend, -kSub / 2, kSub / 2) : 0;
            };
            motions[bx] = {int16_t(best.x * kSub + between(around[0], around[1])),
                           int16_t(best.y * kSub + between(around[2], around[3]))};
        }
    }
}

// kMedian: the 3x3 vector median, unless a block's own motion matches clearly
// better there.
void CpuMotion::median(bool forward, int fromRow, int toRow) {
    const Field& in = field_[forward ? 0 : 1][0];
    Field& out = smooth_[forward ? 0 : 1];
    const Plane& source = (forward ? first() : second()).level[0];
    const Plane& target = (forward ? second() : first()).level[0];
    const auto matchCost = [&](int bx, int by, Vector v) {
        const int x = std::clamp(bx * 8 * kSub + v.x, -9 * kSub, target.width * kSub),
                  y = std::clamp(by * 8 * kSub + v.y, -9 * kSub, target.height * kSub);
        return float(differenceBetween(source.row(by * 8) + bx * 8, source.stride, target.row(y >> 5) + (x >> 5),
                                       target.stride, x & (kSub - 1), y & (kSub - 1))) /
               64.f;
    };
    for (int by = fromRow; by < toRow; ++by) {
        std::memcpy(out.cost(by), in.cost(by), size_t(in.width) * sizeof(uint16_t));
        const Vector* lines[3] = {in.row(by - 1), in.row(by), in.row(by + 1)};
        Vector* to = out.row(by);
        for (int bx = 0; bx < in.width; bx += 8) {
            int16x8_t x[9], y[9];
            for (int i = 0; i < 9; ++i) {
                const int16x8x2_t v = vld2q_s16(&lines[i / 3][bx + i % 3 - 1].x);
                x[i] = v.val[0];
                y[i] = v.val[1];
            }
            uint16x8_t sums[9];
            for (auto& sum : sums) sum = vdupq_n_u16(0);
            for (int i = 0; i < 9; ++i) {
                for (int j = i + 1; j < 9; ++j) {
                    // Halved, so the sum of eight stays within 16 bits.
                    const uint16x8_t apart = vhaddq_u16(vreinterpretq_u16_s16(vabdq_s16(x[i], x[j])),
                                                        vreinterpretq_u16_s16(vabdq_s16(y[i], y[j])));
                    sums[i] = vqaddq_u16(sums[i], apart);
                    sums[j] = vqaddq_u16(sums[j], apart);
                }
            }
            uint16x8_t closest = sums[4];
            int16x8_t bestX = x[4], bestY = y[4];
            for (int i = 0; i < 9; ++i) {
                if (i == 4) continue;
                const uint16x8_t nearer = vcltq_u16(sums[i], closest);
                closest = vbslq_u16(nearer, sums[i], closest);
                bestX = vbslq_s16(nearer, x[i], bestX);
                bestY = vbslq_s16(nearer, y[i], bestY);
            }
            const int count = std::min(8, in.width - bx);
            Vector chosen[8];
            const int16x8x2_t both{{bestX, bestY}};
            vst2q_s16(&chosen[0].x, both);
            const uint16x8_t apart = vreinterpretq_u16_s16(vaddq_s16(vabdq_s16(bestX, x[4]), vabdq_s16(bestY, y[4])));
            uint64_t apartBits =
                vget_lane_u64(vreinterpret_u64_u8(vmovn_u16(vcgtq_u16(apart, vdupq_n_u16(kSub / 2)))), 0);
            for (; apartBits; apartBits &= ~(0xffull << (__builtin_ctzll(apartBits) & ~7))) {
                const int i = __builtin_ctzll(apartBits) >> 3;
                if (i >= count) break;
                const Vector own = lines[1][bx + i];
                const int dx = chosen[i].x - own.x, dy = chosen[i].y - own.y;
                if (dx * dx + dy * dy <= kSub * kSub / 4) continue;
                const float ownCost = matchCost(bx + i, by, own);
                if (ownCost <= kKeepCost && matchCost(bx + i, by, chosen[i]) > ownCost * kKeepRatio + kKeepMargin)
                    chosen[i] = own;
            }
            std::memcpy(to + bx, chosen, size_t(count) * sizeof(Vector));
        }
    }
}

// Marks the blocks whose motion the other direction leads back from.
void CpuMotion::confirm(bool forward, int fromRow, int toRow) {
    Field& in = smooth_[forward ? 0 : 1];
    const Field& opposite = smooth_[forward ? 1 : 0];
    for (int by = fromRow; by < toRow; ++by) {
        const Vector* motions = in.row(by);
        uint8_t* marks = in.mark(by);
        for (int bx = 0; bx < in.width; ++bx) {
            const Vector v = motions[bx];
            const int x = std::clamp((bx * 8 * kSub + 4 * kSub + v.x) >> 8, 0, in.width - 1);
            const int y = std::clamp((by * 8 * kSub + 4 * kSub + v.y) >> 8, 0, in.height - 1);
            const Vector back = opposite.row(y)[x];
            const int dx = back.x + v.x, dy = back.y + v.y;
            bool good = std::abs(dx) + std::abs(dy) <= kSub;
            if (!good) {
                const float limit = float(kSub) + 0.125f * length(v.x, v.y);
                good = float(dx * dx + dy * dy) <= limit * limit;
            }
            marks[bx] = good ? 0xff : 0;
        }
    }
}

const CpuMotion::Result& CpuMotion::analyze(int before, int after, bool follows, Crew& crew) {
    if (!levels_) return result_;
    before_ = before;
    after_ = after;
    if (!follows) {
        std::memset(result_.camera, 0, sizeof(result_.camera));
        std::memset(result_.stats, 0, sizeof(result_.stats));
    }
    matchFade();
    // Both directions of |rows| rows, a few rows at a time.
    const auto bothWays = [&](int rows, int each, const std::function<void(bool, int, int)>& work) {
        const int parts = groups(rows, each);
        crew.run(2 * parts, [&](int i) {
            const int part = i / 2;
            work(i % 2 == 0, part * each, std::min(rows, (part + 1) * each));
        });
    };
    const int top = levels_ - 1, shared = std::min(1, top - 1);  // the levels shared out by rows, from this one down
    crew.run(2, [&](int i) {
        searchTop(i == 0, top);
        for (int level = top - 1; level > shared; --level) {
            refine<false>(i == 0, level, 0, gridHeight_[level]);
            field_[i][level].extend();
        }
    });
    for (int level = shared; level >= 0; --level) {
        bothWays(gridHeight_[level], 4, [&](bool forward, int from, int to) {
            if (level == 0)
                refine<true>(forward, level, from, to);
            else
                refine<false>(forward, level, from, to);
        });
        for (auto& field : field_) field[level].extend();
    }
    bothWays(gridHeight_[0], 8, [&](bool forward, int from, int to) { median(forward, from, to); });
    bothWays(gridHeight_[0], 8, [&](bool forward, int from, int to) { confirm(forward, from, to); });
    for (Field& field : smooth_) {
        field.extend();
        field.extendMarks();
    }
    fitCamera();
    measure();
    const int rows = gridHeight_[0], parts = groups(rows, 8);
    std::atomic<int> detailed{0}, stood{0};
    crew.run(3 * parts, [&](int i) {
        const int from = i / 3 * 8, to = std::min(rows, from + 8);
        if (i % 3 < 2) {
            fillOccluded(i % 3 == 0, from, to);
            return;
        }
        int withDetail = 0, still = 0;
        standingTiles(from, to, withDetail, still);
        detailed += withDetail;
        stood += still;
    });
    result_.standing = detailed ? float(stood) / float(detailed) : 1.f;
    return result_;
}
#else
void CpuMotion::resize(int, int) {}
void CpuMotion::take(int, const uint8_t*, int, Crew&) {}
const CpuMotion::Result& CpuMotion::analyze(int, int, bool, Crew&) { return result_; }
#endif
}  // namespace framegen
