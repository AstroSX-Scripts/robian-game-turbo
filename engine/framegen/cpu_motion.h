#pragma once
// The motion between two frames, found on the CPU from their half-resolution
// lumas. It stands in for the passes kFade to kStaticTiles of shaders.h, which
// take GPU time a heavy game needs for itself.
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

namespace framegen {

// Written for the vector units of 64-bit ARM; elsewhere the GPU searches.
#if defined(__aarch64__)
inline constexpr bool kCpuMotion = true;
#else
inline constexpr bool kCpuMotion = false;
#endif

// A few threads that share one job at a time with the thread that gives it.
class Crew {
public:
    explicit Crew(int helpers);
    ~Crew();
    // Calls work(0) to work(count - 1), each once, and returns when all are done.
    void run(int count, const std::function<void(int)>& work);
    // Between these two, helpers stay awake for the next job.
    void begin() { gathered_ = true; }
    void end() { gathered_ = false; }

private:
    void help();
    void share(const std::function<void(int)>& work, int count);
    std::vector<std::thread> threads_;
    std::mutex mutex_;
    std::condition_variable wake_, done_;
    const std::function<void(int)>* work_ = nullptr;
    int count_ = 0, helping_ = 0;
    std::atomic<int> next_{0};
    std::atomic<uint64_t> job_{0};
    std::atomic<bool> gathered_{false};
    bool stopping_ = false;
};

class CpuMotion {
public:
    static constexpr int kMaxLevels = 5, kFrames = 3;
    // What the textures of the same meaning in interpolator.cpp hold.
    struct Result {
        std::vector<uint16_t> forward, backward;  // flowF_[0], flowB_[0], four half floats a block
        std::vector<uint16_t> still;              // staticMask_, the same
        float camera[7][4] = {};                  // cameraTexture_
        float stats[4] = {};                      // statsTexture_
        bool faded = false;                       // the first frame's luma needs gain and offset (0..1)
        float gain = 1.f, offset = 0.f;
        float standing = 1.f;                     // of the tiles with detail, the share that stood still
    };

    // |width| x |height|: of the frames, not of the luma.
    void resize(int width, int height);
    // A frame's luma, top row first, kept under |index| until the next one there.
    void take(int index, const uint8_t* luma, int stride, Crew& crew);
    // The motion from the frame under |before| to the one under |after|.
    // |follows|: the last pair ended with |before|, so its camera is a guess at
    // this one's.
    const Result& analyze(int before, int after, bool follows, Crew& crew);

private:
    struct Vector {
        int16_t x, y;
    };
    // A picture whose edge goes on around it, as a texture's clamped to its edge.
    struct Plane {
        static constexpr int kPad = 32;
        int width = 0, height = 0, stride = 0;
        std::vector<uint8_t> bytes;
        uint8_t* row(int y) { return bytes.data() + (y + kPad) * stride + kPad; }
        const uint8_t* row(int y) const { return bytes.data() + (y + kPad) * stride + kPad; }
        void size(int w, int h);
        void padSides(int fromRow, int toRow);
        void padEnds();
    };
    struct Frame {
        Plane level[kMaxLevels];
    };
    // A motion and its cost (sum of differences) per block, the edge going on
    // around it as well.
    struct Field {
        static constexpr int kBorder = 2;
        int width = 0, height = 0, stride = 0;
        std::vector<Vector> motions;
        std::vector<uint16_t> costs;
        std::vector<uint8_t> marks;
        int at(int x, int y) const { return (y + kBorder) * stride + x + kBorder; }
        Vector* row(int y) { return &motions[size_t(at(0, y))]; }
        const Vector* row(int y) const { return &motions[size_t(at(0, y))]; }
        uint16_t* cost(int y) { return &costs[size_t(at(0, y))]; }
        const uint16_t* cost(int y) const { return &costs[size_t(at(0, y))]; }
        uint8_t* mark(int y) { return &marks[size_t(at(0, y))]; }
        const uint8_t* mark(int y) const { return &marks[size_t(at(0, y))]; }
        void size(int w, int h);
        void extend();
        void extendMarks();
    };

    void downsample(Frame& frame, int level, int fromRow, int toRow);
    void pyramid(Frame& frame);
    void matchFade();
    void cameraRow(bool forward, int level, int row, Vector* out) const;
    void searchTop(bool forward, int level);
    template <bool kFinest> void refine(bool forward, int level, int fromRow, int toRow);
    void median(bool forward, int fromRow, int toRow);
    void confirm(bool forward, int fromRow, int toRow);
    void fitCamera();
    void measure();
    void fillOccluded(bool forward, int fromRow, int toRow);
    void standingTiles(int fromRow, int toRow, int& detailed, int& stood);
    const Frame& first() const { return result_.faded ? fadedFrame_ : frame_[before_]; }
    const Frame& second() const { return frame_[after_]; }

    int fullWidth_ = 0, fullHeight_ = 0, levels_ = 0;
    int width_[kMaxLevels] = {}, height_[kMaxLevels] = {}, gridWidth_[kMaxLevels] = {}, gridHeight_[kMaxLevels] = {};
    Frame frame_[kFrames], fadedFrame_;
    int before_ = 0, after_ = 0;
    // [0] forward. Whole pixels of the level, except on level 0: kSub to a pixel.
    Field field_[2][kMaxLevels], smooth_[2];
    Result result_;
};

// Runs the search on a thread of its own, one pair at a time: the presenter
// has frames to show meanwhile.
class MotionThread {
public:
    struct Job {
        int before = 0, after = 0;                    // the pair, by CpuMotion's index
        const uint8_t* luma[2] = {nullptr, nullptr};  // of the two, null: taken by an earlier job
        int stride = 0;
        bool follows = false;
    };

    // |finished| is called on that thread after each job.
    explicit MotionThread(std::function<void()> finished);
    ~MotionThread();
    bool busy() const { return busy_.load(std::memory_order_acquire); }
    void wait();
    // The rest only when not busy.
    void resize(int width, int height) { motion_.resize(width, height); }
    void start(const Job& job);
    const CpuMotion::Result& result() const { return *result_; }
    double milliseconds() const { return milliseconds_; }  // of the last job

private:
    void run();
    std::function<void()> finished_;
    CpuMotion motion_;
    const CpuMotion::Result* result_ = nullptr;
    double milliseconds_ = 0.0;
    Job job_;
    std::mutex mutex_;
    std::condition_variable changed_;
    std::atomic<bool> busy_{false};
    bool stopping_ = false;
    std::thread thread_;
};

}  // namespace framegen
