// The motion search and what follows it (kFade to kStaticTiles of shaders.h) on
// the CPU's vector units, and the thread that runs it.
#include "cpu_motion.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <pthread.h>
#include <sys/resource.h>
#if defined(__aarch64__)
#include <arm_neon.h>
#endif

namespace fgv2 {

Crew::Crew(int helpers) {
    for (int i = 0; i < helpers; ++i) threads_.emplace_back(&Crew::help, this);
}

Crew::~Crew() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stopping_ = true;
        gathered_ = false;
    }
    wake_.notify_all();
    for (std::thread& thread : threads_) thread.join();
}

void Crew::share(const std::function<void(int)>& work, int count) {
    for (int i; (i = next_.fetch_add(1)) < count;) work(i);
}

void Crew::help() {
    uint64_t seen = 0;
    std::unique_lock<std::mutex> lock(mutex_);
    for (;;) {
        while (!stopping_ && !(work_ && job_ != seen)) {
            if (!gathered_) {
                wake_.wait(lock);
                continue;
            }
            lock.unlock();
            while (gathered_ && job_ == seen) {
#if defined(__aarch64__)
                asm volatile("yield");
#endif
            }
            lock.lock();
            // Too late for that job: the next one is not far.
            if (!work_) seen = job_;
        }
        if (stopping_) return;
        seen = job_;
        ++helping_;
        const auto& work = *work_;
        const int count = count_;
        lock.unlock();
        share(work, count);
        lock.lock();
        if (--helping_ == 0) done_.notify_one();
    }
}

void Crew::run(int count, const std::function<void(int)>& work) {
    if (threads_.empty() || count <= 1) {
        for (int i = 0; i < count; ++i) work(i);
        return;
    }
    {
        std::lock_guard<std::mutex> lock(mutex_);
        work_ = &work;
        count_ = count;
        next_ = 0;
        ++job_;
    }
    wake_.notify_all();
    share(work, count);
    // A helper that has not woken up yet is not waited for.
    std::unique_lock<std::mutex> lock(mutex_);
    work_ = nullptr;
    done_.wait(lock, [&] { return helping_ == 0; });
}

MotionThread::MotionThread(std::function<void()> finished) : finished_(std::move(finished)), thread_(&MotionThread::run, this) {}

MotionThread::~MotionThread() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stopping_ = true;
    }
    changed_.notify_all();
    thread_.join();
}

void MotionThread::start(const Job& job) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        job_ = job;
        busy_.store(true, std::memory_order_release);
    }
    changed_.notify_all();
}

void MotionThread::wait() {
    std::unique_lock<std::mutex> lock(mutex_);
    changed_.wait(lock, [&] { return !busy_; });
}

void MotionThread::run() {
    pthread_setname_np(pthread_self(), "FrameGenMotion");
    setpriority(PRIO_PROCESS, 0, -4);  // as the presenter's; the helper takes it over
    Crew crew(1);
    std::unique_lock<std::mutex> lock(mutex_);
    for (;;) {
        changed_.wait(lock, [&] { return busy_ || stopping_; });
        if (!busy_) return;
        const Job job = job_;
        lock.unlock();
        const auto start = std::chrono::steady_clock::now();
        crew.begin();
        const int index[2] = {job.before, job.after};
        for (int i = 0; i < 2; ++i)
            if (job.luma[i]) motion_.take(index[i], job.luma[i], job.stride, crew);
        result_ = &motion_.analyze(job.before, job.after, job.follows, crew);
        crew.end();
        milliseconds_ = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        lock.lock();
        busy_.store(false, std::memory_order_release);
        changed_.notify_all();
        lock.unlock();
        if (finished_) finished_();
        lock.lock();
    }
}

#if defined(__aarch64__)
namespace {

constexpr int kSub = 32;  // steps to a half-resolution pixel
constexpr int kLambda = 4;
constexpr float kSceneCutCost = 6.f;
constexpr float kSceneCutFraction = 0.65f;
constexpr float kLostFraction = 0.3f;
constexpr float kConfirmed = 0.42f;
constexpr int kFilledCost = 32;
constexpr float kCameraMaxCost = 12.f;
constexpr int kCameraMinInliers = 48;
constexpr float kKeepCost = 6.f;
constexpr float kKeepRatio = 1.5f;
constexpr float kKeepMargin = 1.5f;
constexpr float kFadeMinDistance = 1.5f;
constexpr int kTopRadius = 22, kSteps = 3;

inline int groups(int count, int size) { return (count + size - 1) / size; }

// An 8x8 block, two rows to a register.
struct Block {
    uint8x16_t rows[4];
};
inline uint8x16_t twoRows(const uint8_t* p, int stride) { return vcombine_u8(vld1_u8(p), vld1_u8(p + stride)); }
inline Block load(const uint8_t* p, int stride) {
    return {{twoRows(p, stride), twoRows(p + 2 * stride, stride), twoRows(p + 4 * stride, stride),
             twoRows(p + 6 * stride, stride)}};
}
inline int difference(const Block& a, const uint8_t* p, int stride) {
    uint16x8_t sum = vpaddlq_u8(vabdq_u8(a.rows[0], twoRows(p, stride)));
    sum = vpadalq_u8(sum, vabdq_u8(a.rows[1], twoRows(p + 2 * stride, stride)));
    sum = vpadalq_u8(sum, vabdq_u8(a.rows[2], twoRows(p + 4 * stride, stride)));
    sum = vpadalq_u8(sum, vabdq_u8(a.rows[3], twoRows(p + 6 * stride, stride)));
    return int(vaddlvq_u16(sum));
}

// The same for a place between pixels: |x|, |y| in steps of 1 / kSub.
int differenceBetween(const uint8_t* own, int ownStride, const uint8_t* at, int stride, int x, int y) {
    const uint8x8_t x1 = vdup_n_u8(uint8_t(x)), x0 = vdup_n_u8(uint8_t(kSub - x));
    const uint8x8_t y1 = vdup_n_u8(uint8_t(y)), y0 = vdup_n_u8(uint8_t(kSub - y));
    const auto line = [&](const uint8_t* p) { return vrshrn_n_u16(vmlal_u8(vmull_u8(vld1_u8(p), x0), vld1_u8(p + 1), x1), 5); };
    uint8x8_t above = line(at);
    uint16x8_t sum = vdupq_n_u16(0);
    for (int row = 0; row < 8; ++row) {
        const uint8x8_t below = line(at + (row + 1) * stride);
        sum = vabal_u8(sum, vrshrn_n_u16(vmlal_u8(vmull_u8(above, y0), below, y1), 5), vld1_u8(own + row * ownStride));
        above = below;
    }
    return int(vaddlvq_u16(sum));
}

inline float length(float x, float y) { return std::sqrt(x * x + y * y); }
inline uint32_t bitsOf(const void* vector) {
    uint32_t bits;
    std::memcpy(&bits, vector, sizeof(bits));
    return bits;
}

}  // namespace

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
        std::memcpy(row(height - 1 + y) - kBorder, row(height - 1) - kBorder, size_t(width + 2 * kBorder) * sizeof(Vector));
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
        for (int y = from; y < to; ++y) std::memcpy(plane.row(y), luma + size_t(y) * size_t(stride), size_t(plane.width));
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
    const float(*m)[4] = result_.camera + (forward ? 0 : 3);
    const float s = 0.5f * float(fullWidth_), cy = 0.5f * float(fullHeight_), pixel = float(2 << level);
    const float py = ((float(row * 8) + 4.f) * pixel - cy) / s;
    const float32x4_t rest[3] = {vdupq_n_f32(m[0][1] * py + m[0][2]), vdupq_n_f32(m[1][1] * py + m[1][2]), vdupq_n_f32(m[2][1] * py + m[2][2])};
    // In level pixels, clear of what 16 bits hold.
    const float32x4_t scale = vdupq_n_f32(s / pixel), limit = vdupq_n_f32(4000.f), lowest = vdupq_n_f32(0.05f);
    const float first[4] = {0.f, 1.f, 2.f, 3.f};
    float32x4_t index = vld1q_f32(first);
    for (int x = 0; x < width; x += 4, index = vaddq_f32(index, vdupq_n_f32(4.f))) {
        const float32x4_t px = vsubq_f32(vdivq_f32(vmulq_n_f32(vmlaq_n_f32(vdupq_n_f32(4.f), index, 8.f), pixel), vdupq_n_f32(s)), vdupq_n_f32(1.f));
        const float32x4_t qx = vmlaq_n_f32(rest[0], px, m[0][0]), qy = vmlaq_n_f32(rest[1], px, m[1][0]), qz = vmlaq_n_f32(rest[2], px, m[2][0]);
        const uint32x4_t ahead = vcgtq_f32(qz, lowest);
        const float32x4_t vx = vmulq_f32(vsubq_f32(vdivq_f32(qx, qz), px), scale), vy = vmulq_f32(vsubq_f32(vdivq_f32(qy, qz), vdupq_n_f32(py)), scale);
        const auto whole = [&](float32x4_t v) {
            const float32x4_t bounded = vminq_f32(vmaxq_f32(v, vnegq_f32(limit)), limit);
            return vmovn_s32(vandq_s32(vcvtmq_s32_f32(vaddq_f32(bounded, vdupq_n_f32(0.5f))), vreinterpretq_s32_u32(ahead)));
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
            const auto cost = [&](int x, int y) { return difference(own, target.row(placeY(y)) + placeX(x), target.stride); };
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
        const auto cells = [&](int y) { return reinterpret_cast<const uint32_t*>(above.row(std::clamp(y, -Field::kBorder, above.height + 1))); };
        const uint32_t *line[5] = {cells(py - 2), cells(py - 1), cells(py), cells(py + 1), cells(py + 2)};
        // Zero where all that a block takes from the level above is one motion.
        for (int x = 0; x < above.width; ++x) {
            const uint32_t own = line[2][x];
            uint32_t other = (line[0][x] ^ own) | (line[4][x] ^ own) | (line[2][x - 2] ^ own) | (line[2][x + 2] ^ own) |
                             (line[2][x - 1] ^ own) | (line[2][x + 1] ^ own);
            for (int row = 1; row <= 3; row += 2) other |= (line[row][x - 1] ^ own) | (line[row][x] ^ own) | (line[row][x + 1] ^ own);
            alike[size_t(x)] = other;
        }
        Vector* motions = out.row(by);
        uint16_t* costs = out.cost(by);
        for (int bx = 0; bx < width; ++bx) {
            const int px = bx / 2, sx = (bx & 1) * 2 - 1;
            const Block own = load(source.row(by * 8) + bx * 8, source.stride);
            const uint8_t* base = target.row(by * 8) + bx * 8;
            const int lowX = -8 - bx * 8, highX = target.width - bx * 8, lowY = -8 - by * 8, highY = target.height - by * 8;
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
            const auto penaltyOf = [&](int x, int y) { return kLambda * (std::abs(x - prediction.x) + std::abs(y - prediction.y)); };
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
            motions[bx] = {int16_t(best.x * kSub + between(around[0], around[1])), int16_t(best.y * kSub + between(around[2], around[3]))};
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
        const int x = std::clamp(bx * 8 * kSub + v.x, -9 * kSub, target.width * kSub), y = std::clamp(by * 8 * kSub + v.y, -9 * kSub, target.height * kSub);
        return float(differenceBetween(source.row(by * 8) + bx * 8, source.stride, target.row(y >> 5) + (x >> 5), target.stride, x & (kSub - 1),
                                       y & (kSub - 1))) / 64.f;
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
                    const uint16x8_t apart = vhaddq_u16(vreinterpretq_u16_s16(vabdq_s16(x[i], x[j])), vreinterpretq_u16_s16(vabdq_s16(y[i], y[j])));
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
            uint64_t apartBits = vget_lane_u64(vreinterpret_u64_u8(vmovn_u16(vcgtq_u16(apart, vdupq_n_u16(kSub / 2)))), 0);
            for (; apartBits; apartBits &= ~(0xffull << (__builtin_ctzll(apartBits) & ~7))) {
                const int i = __builtin_ctzll(apartBits) >> 3;
                if (i >= count) break;
                const Vector own = lines[1][bx + i];
                const int dx = chosen[i].x - own.x, dy = chosen[i].y - own.y;
                if (dx * dx + dy * dy <= kSub * kSub / 4) continue;
                const float ownCost = matchCost(bx + i, by, own);
                if (ownCost <= kKeepCost && matchCost(bx + i, by, chosen[i]) > ownCost * kKeepRatio + kKeepMargin) chosen[i] = own;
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
        const float x = float(bx * 8 + 4) * 2.f, y = float(by * 8 + 4) * 2.f, vx = float(v.x) * (2.f / kSub), vy = float(v.y) * (2.f / kSub);
        const bool good = field.mark(by)[bx] && float(field.cost(by)[bx]) <= kCameraMaxCost * 64.f;
        samples[i] = {(x - cx) / s, (y - cy) / s, (x + vx - cx) / s, (y + vy - cy) / s, length(vx, vy), good, good};
    }
    Map h{{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}}};
    int inliers = 0;
    for (int round = 0; round < 4; ++round) {
        double matrix[8][9] = {};
        for (const Sample& q : samples) {
            if (!q.in) continue;
            const double rows[2][6] = {{q.x, q.y, 1, -q.x * q.u, -q.y * q.u, q.u - q.x}, {q.x, q.y, 1, -q.x * q.v, -q.y * q.v, q.v - q.y}};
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
        h = {{{float(1 + e[0]), float(e[1]), float(e[2])}, {float(e[3]), float(1 + e[4]), float(e[5])}, {float(e[6]), float(e[7]), 1.f}}};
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
    const auto minor = [&](int a, int b, int c, int d) { return double(m[a][b]) * m[c][d] - double(m[a][d]) * m[c][b]; };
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

// kOcclusion, and the result as half floats.
void CpuMotion::fillOccluded(bool forward, int fromRow, int toRow) {
    const Field& in = smooth_[forward ? 0 : 1];
    std::vector<uint16_t>& out = forward ? result_.forward : result_.backward;
    const bool haveCamera = result_.camera[6][0] > 0.5f;
    const float(*m)[4] = result_.camera + (forward ? 0 : 3);
    const float s = 0.5f * float(fullWidth_), midX = 0.5f * float(fullWidth_), midY = 0.5f * float(fullHeight_);
    std::vector<Vector> motions(size_t(in.width) + 8);
    std::vector<uint16_t> costs(size_t(in.width) + 8);
    for (int by = fromRow; by < toRow; ++by) {
        std::memcpy(motions.data(), in.row(by), size_t(in.width) * sizeof(Vector));
        std::memcpy(costs.data(), in.cost(by), size_t(in.width) * sizeof(uint16_t));
        const uint8_t* marks = in.mark(by);
        for (int bx = 0; bx < in.width; ++bx) {
            if (marks[bx]) continue;
            const float cx = float(bx * 8 + 4) * 2.f, cy = float(by * 8 + 4) * 2.f;
            float cameraX = 0.f, cameraY = 0.f, wantX, wantY;  // want: level 0 pixels
            if (haveCamera) {
                const float px = (cx - midX) / s, py = (cy - midY) / s;
                const float qz = m[2][0] * px + m[2][1] * py + m[2][2];
                if (qz > 0.05f) {
                    cameraX = (m[0][0] * px + m[0][1] * py + m[0][2]) / qz * s + midX - cx;
                    cameraY = (m[1][0] * px + m[1][1] * py + m[1][2]) / qz * s + midY - cy;
                }
                wantX = 0.5f * cameraX;
                wantY = 0.5f * cameraY;
            } else {
                wantX = forward ? result_.stats[1] : -result_.stats[1];
                wantY = forward ? result_.stats[2] : -result_.stats[2];
            }
            const float limit = 1000.f;
            const int16x8_t x = vdupq_n_s16(int16_t(std::clamp(wantX, -limit, limit) * kSub)), y = vdupq_n_s16(int16_t(std::clamp(wantY, -limit, limit) * kSub));
            uint32_t closest = ~0u;
            for (int row = -2; row <= 2; ++row) {
                static constexpr uint16_t kFive[8] = {0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0, 0, 0};
                const uint16x8_t good = vandq_u16(vreinterpretq_u16_s16(vmovl_s8(vld1_s8(reinterpret_cast<const int8_t*>(in.mark(by + row) + bx - 2)))), vld1q_u16(kFive));
                if (vmaxvq_u16(good) == 0) continue;
                const Vector* near = in.row(by + row) + bx - 2;
                const int16x8x2_t v = vld2q_s16(&near->x);
                const int16x8_t dx = vqsubq_s16(v.val[0], x), dy = vqsubq_s16(v.val[1], y);
                uint32_t apart[8];
                vst1q_u32(apart, vorrq_u32(vreinterpretq_u32_s32(vmlal_s16(vmull_s16(vget_low_s16(dx), vget_low_s16(dx)), vget_low_s16(dy), vget_low_s16(dy))),
                                           vreinterpretq_u32_s32(vmovl_s16(vreinterpret_s16_u16(vmvn_u16(vget_low_u16(good)))))));
                vst1q_u32(apart + 4, vorrq_u32(vreinterpretq_u32_s32(vmlal_s16(vmull_s16(vget_high_s16(dx), vget_high_s16(dx)), vget_high_s16(dy), vget_high_s16(dy))),
                                               vreinterpretq_u32_s32(vmovl_s16(vreinterpret_s16_u16(vmvn_u16(vget_high_u16(good)))))));
                for (int i = 0; i < 5; ++i) {
                    if (apart[i] < closest) {
                        closest = apart[i];
                        motions[size_t(bx)] = near[i];
                    }
                }
            }
            if (closest != ~0u) {
                costs[size_t(bx)] = std::max<uint16_t>(costs[size_t(bx)], kFilledCost * 64);
            } else if (haveCamera) {
                const float margin = length(cameraX, cameraY) + 8.f;
                if (cx < margin || cy < margin || cx > float(fullWidth_) - margin || cy > float(fullHeight_) - margin) {
                    motions[size_t(bx)] = {int16_t(std::clamp(wantX, -limit, limit) * kSub), int16_t(std::clamp(wantY, -limit, limit) * kSub)};
                    costs[size_t(bx)] = std::max<uint16_t>(costs[size_t(bx)], kFilledCost * 64);
                }
            }
        }
        uint16_t* to = &out[size_t(by * in.width) * 4];
        for (int bx = 0; bx < in.width; bx += 4) {
            const int16x4x2_t v = vld2_s16(&motions[size_t(bx)].x);
            const auto half = [](float32x4_t value) { return vreinterpret_u16_f16(vcvt_f16_f32(value)); };
            const uint16x4x4_t texels{{half(vcvtq_n_f32_s32(vmovl_s16(v.val[0]), 5)), half(vcvtq_n_f32_s32(vmovl_s16(v.val[1]), 5)),
                                       half(vcvtq_n_f32_u32(vmovl_u16(vld1_u16(&costs[size_t(bx)])), 6)), vdup_n_u16(0x3c00)}};
            uint16_t four[16];
            vst4_u16(four, texels);
            std::memcpy(to + bx * 4, four, size_t(std::min(4, in.width - bx)) * 8);
        }
    }
}

// kStaticTiles.
void CpuMotion::standingTiles(int fromRow, int toRow, int& detailed, int& stood) {
    const Plane &before = first().level[0], &after = second().level[0];
    const int width = gridWidth_[0];
    const uint8x16_t inside = vreinterpretq_u8_u64(vdupq_n_u64(0x00ffffffffffffffull)), step = vdupq_n_u8(10);
    for (int by = fromRow; by < toRow; ++by) {
        const Vector* motions = smooth_[0].row(by);
        const uint16_t *costF = smooth_[0].cost(by), *costB = smooth_[1].cost(by);
        uint16_t* out = &result_.still[size_t(by * width) * 4];
        for (int bx = 0; bx < width; bx += 2) {
            const uint8_t *a = before.row(by * 8) + bx * 8, *b = after.row(by * 8) + bx * 8;
            uint8x16_t moved = vdupq_n_u8(0), edges = moved, detail = moved;
            uint8x16_t p = vld1q_u8(a), q = vld1q_u8(b);
            for (int y = 0; y < 8; ++y) {
                const uint8x16_t belowP = y < 7 ? vld1q_u8(a + (y + 1) * before.stride) : p, belowQ = y < 7 ? vld1q_u8(b + (y + 1) * after.stride) : q;
                const uint8x16_t rightP = vandq_u8(vabdq_u8(p, vextq_u8(p, p, 1)), inside), rightQ = vandq_u8(vabdq_u8(q, vextq_u8(q, q, 1)), inside);
                const uint8x16_t downP = vabdq_u8(p, belowP), downQ = vabdq_u8(q, belowQ);
                const uint8x16_t apart = veorq_u8(p, q);
                moved = vorrq_u8(moved, apart);
                const uint8x16_t edge = vcgtq_u8(vmaxq_u8(vminq_u8(rightP, rightQ), vminq_u8(downP, downQ)), step);
                edges = vsubq_u8(edges, vbicq_u8(edge, vtstq_u8(apart, apart)));
                detail = vorrq_u8(detail, vcgtq_u8(vmaxq_u8(rightQ, downQ), step));
                p = belowP;
                q = belowQ;
            }
            const uint64x2_t movedBits = vreinterpretq_u64_u8(moved), detailBits = vreinterpretq_u64_u8(detail);
            const uint64x2_t edgeCounts = vpaddlq_u32(vpaddlq_u16(vpaddlq_u8(edges)));
            const uint64_t movedOf[2] = {vgetq_lane_u64(movedBits, 0), vgetq_lane_u64(movedBits, 1)};
            const uint64_t detailOf[2] = {vgetq_lane_u64(detailBits, 0), vgetq_lane_u64(detailBits, 1)};
            const uint64_t edgesOf[2] = {vgetq_lane_u64(edgeCounts, 0), vgetq_lane_u64(edgeCounts, 1)};
            for (int i = 0; i < 2 && bx + i < width; ++i) {
                float still = movedOf[i] ? 0.f : 1.f;
                const float cost = float(std::min(costF[bx + i], costB[bx + i])) / 64.f;
                if (movedOf[i] && cost >= 1.5f) {
                    uint32x4_t squareP = vdupq_n_u32(0), squareQ = squareP, product = squareP;
                    uint16x8_t sumP = vdupq_n_u16(0), sumQ = sumP;
                    for (int y = 0; y < 8; ++y) {
                        const uint8x8_t v = vld1_u8(a + y * before.stride + i * 8), w = vld1_u8(b + y * after.stride + i * 8);
                        sumP = vaddw_u8(sumP, v);
                        sumQ = vaddw_u8(sumQ, w);
                        squareP = vpadalq_u16(squareP, vmull_u8(v, v));
                        squareQ = vpadalq_u16(squareQ, vmull_u8(w, w));
                        product = vpadalq_u16(product, vmull_u8(v, w));
                    }
                    const float meanP = float(vaddlvq_u16(sumP)) / 64.f, meanQ = float(vaddlvq_u16(sumQ)) / 64.f;
                    const float varianceP = std::max(float(vaddvq_u32(squareP)) / 64.f - meanP * meanP, 0.f);
                    const float varianceQ = std::max(float(vaddvq_u32(squareQ)) / 64.f - meanQ * meanQ, 0.f);
                    const float covariance = float(vaddvq_u32(product)) / 64.f - meanP * meanQ;
                    if (covariance >= 0.f) {
                        // What is left of the new luma after the best contrast and brightness.
                        const float rest = std::max(varianceQ - covariance * covariance / std::max(varianceP, 0.01f), 0.f);
                        if (rest < 0.49f * cost * cost && rest <= 0.3f * varianceQ + 4.f) still = 2.f;
                    }
                }
                const __fp16 texel[4] = {__fp16(still), __fp16(float(edgesOf[i]) / 64.f), 0, 0};
                std::memcpy(out + (bx + i) * 4, texel, sizeof(texel));
                if (detailOf[i]) {
                    ++detailed;
                    const Vector v = motions[bx + i];
                    stood += v.x * v.x + v.y * v.y < kSub * kSub / 4;
                }
            }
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
            if (level == 0) refine<true>(forward, level, from, to);
            else refine<false>(forward, level, from, to);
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

}  // namespace fgv2
