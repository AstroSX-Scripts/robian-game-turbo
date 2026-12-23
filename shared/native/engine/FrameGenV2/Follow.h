#pragma once
// Follow the finger: learns how a game's camera answers touches, so every frame
// shown can be moved to where the camera will be (README.md, "Following the
// finger"). No GL here; tested by framegen_v2_follow_test.cpp.
#include "Turn.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <mutex>

namespace fgv2 {

struct Look {
    double x = 0.0, y = 0.0;
};

enum class Touch { Down, Move, Up };

// Movement of the fingers that turn the camera (those put down on the right
// half), in window widths, summed over all gestures: lifting a finger is no jump.
class Touches {
public:
    static constexpr int64_t kLateNs = 40000000LL;  // a game that reads its touches this late cannot be followed

    // x, y in window widths. Up with |finger| -1: all of them.
    void on(Touch action, int finger, float x, float y, int64_t timeNs, int64_t nowNs) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (action == Touch::Down) {
            if (x < 0.5f) return;
            for (Finger& f : fingers_)
                if (f.id < 0 || f.id == finger) {
                    f = {finger, x, y};
                    break;
                }
            push(sum_, timeNs);
            return;
        }
        for (Finger& f : fingers_) {
            if (f.id < 0 || (finger >= 0 && f.id != finger)) continue;
            if (finger >= 0) {
                move({x - f.x, y - f.y}, timeNs, nowNs);
                f.x = x;
                f.y = y;
            }
            if (action == Touch::Up) f.id = -1;
        }
    }

    // For a host that knows which movement turns the camera.
    void moved(double dx, double dy, int64_t timeNs, int64_t nowNs) {
        std::lock_guard<std::mutex> lock(mutex_);
        move({dx, dy}, timeNs, nowNs);
    }

    // The sum at |timeNs|. Shortly past the last touch it runs on at the
    // finger's speed: touches arrive in batches.
    Look at(int64_t timeNs) const {
        std::lock_guard<std::mutex> lock(mutex_);
        if (count_ == 0) return {};
        const Sample& last = sample(0);
        if (timeNs >= last.at) {
            const int64_t age = timeNs - last.at, on = std::min(age, std::max<int64_t>(0, 24000000LL - age));
            if (count_ < 2 || on == 0) return last.sum;
            const Sample& before = sample(1);
            const int64_t apart = last.at - before.at;
            if (apart <= 0 || apart > 20000000LL) return last.sum;
            const double k = double(on) / double(apart);
            return {last.sum.x + (last.sum.x - before.sum.x) * k, last.sum.y + (last.sum.y - before.sum.y) * k};
        }
        const int kept = int(std::min<uint64_t>(count_, kSamples));
        int near = 0, far = kept - 1;  // sample(far) is the oldest
        if (timeNs <= sample(far).at) return sample(far).sum;
        while (far - near > 1) {
            const int middle = (near + far) / 2;
            (sample(middle).at > timeNs ? near : far) = middle;
        }
        const Sample &a = sample(far), &b = sample(near);
        const double k = b.at > a.at ? double(timeNs - a.at) / double(b.at - a.at) : 1.0;
        return {a.sum.x + (b.sum.x - a.sum.x) * k, a.sum.y + (b.sum.y - a.sum.y) * k};
    }

    bool any() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return count_ > 0;
    }
    bool late() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return lateNs_ > double(kLateNs);
    }

private:
    static constexpr int kSamples = 1024;  // over a second at 960 touches a second
    struct Sample {
        int64_t at;
        Look sum;
    };
    struct Finger {
        int id = -1;
        float x = 0.f, y = 0.f;
    };

    const Sample& sample(int back) const { return samples_[(count_ - 1 - uint64_t(back)) % kSamples]; }

    void push(Look sum, int64_t timeNs) {
        if (count_ > 0 && timeNs <= sample(0).at) {
            samples_[(count_ - 1) % kSamples].sum = sum;
            return;
        }
        // A resting finger sends nothing: it moved just now, not all along.
        constexpr int64_t kRest = 20000000LL;
        if (count_ > 0 && timeNs - sample(0).at > kRest) {
            const Look before = sample(0).sum;
            samples_[count_++ % kSamples] = {timeNs - kRest / 2, before};
        }
        samples_[count_++ % kSamples] = {timeNs, sum};
    }

    void move(Look by, int64_t timeNs, int64_t nowNs) {
        lateNs_ += 0.05 * (double(std::clamp<int64_t>(nowNs - timeNs, 0, 1000000000LL)) - lateNs_);
        sum_.x += by.x;
        sum_.y += by.y;
        push(sum_, timeNs);
    }

    mutable std::mutex mutex_;
    Sample samples_[kSamples] = {};
    uint64_t count_ = 0;
    Look sum_;
    Finger fingers_[10];
    double lateNs_ = 0.0;
};

// Learns the camera's angle per finger movement and how long after a touch the
// frame showing it is presented, from how the camera turned between real
// frames (Turn.h, which also defines the angles).
class Follower {
public:
    enum class State { Untouched, Late, Learning, Following, Paused };

    static constexpr int kLags = 17;                 // 0 to 4 game periods in quarters
    static constexpr double kMemoryNs = 4e9;         // of swiping
    static constexpr double kEnough = 0.25;          // finger movement, in widths, before the fit counts
    static constexpr int kEnoughPairs = 5;
    static constexpr double kFitNone = 0.55, kFitFull = 0.8;  // share of the camera's motion the finger explains
    static constexpr double kMostAngle = 0.5;
    static constexpr int kAgainst = 12;              // pairs against what was learned before it is given up
    static constexpr float kSlew = 0.06f;            // of the strength, a refresh
    static constexpr double kMoved = 0.002;          // the least finger movement, in widths, that counts

    // Whether the finger moved around the real frames presented at |prevNs| and
    // |stampNs|: only then they teach anything.
    bool teaches(const Touches& touches, int64_t prevNs, int64_t stampNs, double periodNs) const {
        if (prevNs <= 0 || stampNs <= prevNs || periodNs <= 0.0) return false;
        for (int i = 0; i < kLags; ++i) {
            const int64_t lag = int64_t(0.25 * i * periodNs);
            const Look a = touches.at(prevNs - lag), b = touches.at(stampNs - lag);
            if (std::hypot(b.x - a.x, b.y - a.y) >= kMoved) return true;
        }
        return false;
    }

    // The camera turned by |seen| between the two.
    void learn(const Touches& touches, int64_t prevNs, int64_t stampNs, double periodNs, const Turn::Seen& seen) {
        if (!seen.valid || !teaches(touches, prevNs, stampNs, periodNs)) return;
        Look moved[kLags];
        double most = 0.0;
        for (int i = 0; i < kLags; ++i) {
            const int64_t lag = int64_t(0.25 * i * periodNs);
            const Look a = touches.at(prevNs - lag), b = touches.at(stampNs - lag);
            moved[i] = {b.x - a.x, b.y - a.y};
            most = std::max(most, std::hypot(moved[i].x, moved[i].y));
        }
        const Look told = {gain_.x * moved[lag_].x, gain_.y * moved[lag_].y};
        const double expected = std::hypot(told.x, told.y);
        const Look m = {seen.x, seen.y};
        const double size = std::hypot(m.x, m.y);
        if (learned_ && expected > 0.01) {
            const double off = std::hypot(m.x - told.x, m.y - told.y) / std::max(size, expected);
            error_ += 0.5 * (off - error_);
            if (off > 0.8) {  // a menu, or another camera
                if (++against_ >= kAgainst) forget();
                return;
            }
            against_ = 0;
        }
        const double keep = std::exp(-double(stampNs - prevNs) / kMemoryNs);
        pairs_ = pairs_ * keep + 1.0;
        swiped_ = swiped_ * keep + most;
        mm_ = mm_ * keep + m.x * m.x + m.y * m.y;
        int best = lag_;
        for (int i = 0; i < kLags; ++i) {
            Sums& s = sums_[i];
            s.ttX = s.ttX * keep + moved[i].x * moved[i].x;
            s.tmX = s.tmX * keep + moved[i].x * m.x;
            s.ttY = s.ttY * keep + moved[i].y * moved[i].y;
            s.tmY = s.tmY * keep + moved[i].y * m.y;
            if (fit(i) > fit(best) + 1e-4) best = i;
        }
        fit_ = fit(best);
        lag_ = best;
        // The fit is flat around its best: the peak of a parabola, reached gradually.
        double peak = best;
        if (best > 0 && best < kLags - 1) {
            const double below = fit(best - 1), above = fit(best + 1), bend = below - 2.0 * fit_ + above;
            if (bend < -1e-9) peak += std::clamp(0.5 * (below - above) / bend, -0.5, 0.5);
        }
        const double lagNs = 0.25 * peak * periodNs;
        lagNs_ = learned_ ? lagNs_ + 0.3 * (lagNs - lagNs_) : lagNs;
        gain_ = {sums_[best].ttX > kLeastSquare ? sums_[best].tmX / sums_[best].ttX : 0.0,
                 sums_[best].ttY > kLeastSquare ? sums_[best].tmY / sums_[best].ttY : 0.0};
        learned_ = pairs_ >= kEnoughPairs && swiped_ >= kEnough && fit_ > kFitNone;
    }

    // Once a refresh: how much of the shift to apply, and whether any.
    bool step(const Touches& touches) {
        const bool late = touches.late();
        const float wanted = learned_ && !late ? ramp(kFitNone, kFitFull, fit_) * (1.f - ramp(0.5, 0.85, error_)) : 0.f;
        strength_ += std::clamp(wanted - strength_, -kSlew, kSlew);
        state_ = late ? State::Late : !touches.any() ? State::Untouched
                 : !learned_ ? State::Learning : wanted > 0.f ? State::Following : State::Paused;
        return strength_ > 0.f;
    }
    void rest() { strength_ = 0.f; }

    // The touches the frame at |t| between two real frames shows.
    Look shownAt(const Touches& touches, int64_t prevNs, int64_t stampNs, float t) const {
        const Look b = touches.at(stampNs - int64_t(lagNs_));
        if (t >= 1.f || prevNs <= 0) return b;
        const Look a = touches.at(prevNs - int64_t(lagNs_));
        return {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t};
    }

    // The angle from a frame that shows |shown| to the finger at |timeNs|.
    Look angleTo(const Touches& touches, Look shown, int64_t timeNs) const {
        const Look now = touches.at(timeNs);
        Look a = {strength_ * gain_.x * (now.x - shown.x), strength_ * gain_.y * (now.y - shown.y)};
        const double size = std::hypot(a.x, a.y);
        if (size > kMostAngle) a = {a.x * kMostAngle / size, a.y * kMostAngle / size};
        return a;
    }

    State state() const { return state_; }
    float strength() const { return strength_; }
    double lagPeriods() const { return 0.25 * lag_; }
    double fitted() const { return fit_; }
    Look gain() const { return gain_; }
    bool learned() const { return learned_; }

    // The camera's turn between two real frames by the finger alone.
    Look turnBetween(const Touches& touches, int64_t prevNs, int64_t stampNs) const {
        const Look a = shownAt(touches, prevNs, stampNs, 0.f), b = shownAt(touches, prevNs, stampNs, 1.f);
        return {gain_.x * (b.x - a.x), gain_.y * (b.y - a.y)};
    }
private:
    static constexpr double kLeastSquare = 1e-4;
    struct Sums {
        double ttX = 0.0, tmX = 0.0, ttY = 0.0, tmY = 0.0;
    };

    double fit(int i) const {
        const Sums& s = sums_[i];
        double explained = 0.0;
        if (s.ttX > kLeastSquare) explained += s.tmX * s.tmX / s.ttX;
        if (s.ttY > kLeastSquare) explained += s.tmY * s.tmY / s.ttY;
        return mm_ > 1e-5 ? explained / mm_ : 0.0;
    }
    static float ramp(double from, double to, double value) {
        const double x = std::clamp((value - from) / (to - from), 0.0, 1.0);
        return float(x * x * (3.0 - 2.0 * x));
    }
    void forget() {
        for (Sums& s : sums_) s = {};
        pairs_ = swiped_ = mm_ = fit_ = error_ = 0.0;
        gain_ = {};
        against_ = 0;
        learned_ = false;
    }

    Sums sums_[kLags];
    double pairs_ = 0.0, swiped_ = 0.0, mm_ = 0.0, fit_ = 0.0, error_ = 0.0, lagNs_ = 0.0;
    int lag_ = 4, against_ = 0;
    Look gain_;
    bool learned_ = false;
    float strength_ = 0.f;
    State state_ = State::Untouched;
};

}  // namespace fgv2
