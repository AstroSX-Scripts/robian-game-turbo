#include "../../../../../engine/framegen/pacing.h"
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <random>
#include <vector>

using namespace framegen;

namespace {

struct Shown {
    double fresh;    // share of refreshes with a new picture
    double biggest;  // most content time between two refreshes, in refreshes
    double delayMs;  // display time behind content time, on average
    double generated;  // in-between frames a second
    double late;       // share of the frames shown after their refresh
    double startMs;    // Playout::startNs at the end
    int held;          // refreshes that repeat a picture
    double back;       // share of refreshes whose picture is older than the one before
    double realMs;     // from a game frame's present to its own refresh, on average
};

// Presents the pairs of a game at 120 Hz as Session::processFrame does, or all
// at once with |burst|, through Android's queue: three buffers acquired at
// most, one more waiting that the next one replaces, and a compositor that
// decides |ahead| refreshes before each one. |inOrder|: as Android shows frames
// that ask for a time, none replaced, one a refresh. |guess|: with Lead, for
// |turns| pairs in every two times as many when given.
Shown play(const std::vector<int64_t>& stamps, double gameGpu, double analysis, double phase, double ahead, bool burst,
           double take = 0, int multiplier = 0, int extra = 0, bool inOrder = false, bool guess = false, size_t turns = 0) {
    struct Frame { int64_t queued, done, desired; double content; bool first; int64_t stamp; };
    const int64_t R = 8333333;
    Playout playout;
    Lead lead;
    double period = 0;
    Backlog backlog;
    size_t reported = 0;
    std::vector<Frame> frames;
    std::vector<int64_t> shownAt;
    std::deque<size_t> pending;
    size_t next = 0;
    int waiting = -1;
    bool showing = false;
    int64_t refresh = stamps[0] / R * R;
    std::vector<std::pair<int64_t, double>> screen;
    double content = 0;
    // The display up to |until|.
    const auto display = [&](int64_t until) {
        for (; refresh < until; refresh += R) {
            const int64_t decided = refresh - int64_t(ahead * double(R));
            const auto room = [&] { return inOrder || pending.size() + (showing ? 1 : 0) < 3; };
            if (waiting >= 0 && room()) { pending.push_back(size_t(waiting)); waiting = -1; }
            for (; next < frames.size() && frames[next].queued <= decided; ++next) {
                if (waiting < 0 && room()) pending.push_back(next);
                else waiting = int(next);
            }
            int latest = -1;
            while (!pending.empty() && frames[pending.front()].desired <= refresh && frames[pending.front()].done <= decided) {
                latest = int(pending.front());
                pending.pop_front();
                if (inOrder) break;
            }
            if (latest >= 0) {
                showing = true;
                content = frames[size_t(latest)].content;
                shownAt[size_t(latest)] = refresh;
            }
            screen.push_back({refresh, content});
        }
    };
    int64_t now = 0, gpu = 0;
    int generated = 0;
    for (size_t n = 1; n < stamps.size(); ++n) {
        const int64_t ready = stamps[n] + int64_t(gameGpu);
        now = std::max(now, ready) + int64_t(take);
        display(now - 4 * R);
        for (; reported < frames.size() && frames[reported].desired + R / 2 < now - 5 * R; ++reported) {
            const int64_t at = shownAt[reported], target = frames[reported].desired + R / 2;
            const bool pushed = backlog.shown(target, at > target + R / 2, R);
            if (frames[reported].first && !pushed) playout.firstShown(at == 0 || at > target + R / 2, R);
        }
        gpu = std::max(gpu, now) + int64_t(analysis);
        const Playout::Batch batch = playout.plan(stamps[n - 1], stamps[n], ready, now, R, R);
        const Extras extras = Extras::plan(multiplier - batch.refreshes, batch.refreshes, extra);
        period = updatePeriod(period, stamps[n - 1], stamps[n], 250000000);
        lead.plan(guess, turns == 0 || n / turns % 2 == 0, period, R, batch.refreshes);
        const Slots slots(batch.refreshes, batch.refreshes, lead, R, stamps[n] - stamps[n - 1]);
        for (int frame = 1; frame <= batch.refreshes; ++frame) {
            const bool real = slots.real(frame);
            const int parts = extras.frames(slots.place(frame), batch.refreshes);
            const int64_t target = batch.realNs - (batch.refreshes - slots.refresh(frame)) * R;
            if (!burst) now = std::max(now, target - Playout::kAheadRefreshes * R);
            now += 400000;
            if (!real && now > target - R) continue;
            if (!real && backlog.skip(target)) {
                if (backlog.again) playout.startEarlier(R);
                continue;
            }
            gpu = std::max(gpu, now) + int64_t(phase) * parts;
            frames.push_back({now, gpu, target - R / 2,
                              double(stamps[n - 1]) + double(stamps[n] - stamps[n - 1]) * slots.phase(frame),
                              frame == 1, real ? stamps[n] : 0});
            shownAt.push_back(0);
            if (!real) generated += parts;
        }
    }
    display(now);
    Shown result{};
    result.startMs = double(playout.startNs) / 1e6;
    for (size_t i = 0; i < reported; ++i) result.late += shownAt[i] > frames[i].desired + R ? 1.0 / double(reported) : 0;
    result.generated = double(generated) / (double(stamps.back() - stamps[0]) / 1e9);
    int count = 0;
    for (size_t i = 1; i < screen.size(); ++i) {
        if (screen[i].first < stamps[0] + 2000000000LL || screen[i].first > stamps.back()) continue;
        const double step = (screen[i].second - screen[i - 1].second) / double(R);
        ++count;
        if (step > 0.01) ++result.fresh;
        else ++result.held;
        if (step < -0.01) ++result.back;
        result.biggest = std::max(result.biggest, step);
        result.delayMs += (double(screen[i].first) - screen[i].second) / 1e6;
    }
    result.fresh /= count;
    result.back /= count;
    result.delayMs /= count;
    int reals = 0;
    for (size_t i = 0; i < frames.size(); ++i) {
        if (frames[i].stamp < stamps[0] + 2000000000LL || shownAt[i] == 0) continue;
        result.realMs += double(shownAt[i] - frames[i].stamp) / 1e6;
        ++reals;
    }
    result.realMs /= std::max(1, reals);
    return result;
}

struct Load {
    double game, analysis, draw;  // GPU ms: a game frame, a pair, an in-between frame
    bool first;                   // the engine's work goes before the game's
    double late = 0;              // ms from the end of a game frame's work to its fence
};

struct Kept {
    double game, taken;  // game frames a second, those taken in
    double spanMs, delayMs, generated;
    double real;     // share of the frames taken in that got no in-between frames
    double changes;  // of KeepUp's level a minute, after the first one
    double last;     // in-between frames a second over the last |tail| seconds
    double jumpMs;   // most game time between two refreshes shown, after 2 s
};

struct Run {
    double jitter = 0;    // frame times vary by this part of a period
    int seconds = 30, tail = 10;
    int forceAt = -1;     // second in which Force is switched on, -1 = as asked for
    double hitchMs = 0;   // a game frame this long every 20 s
    int multiplier = 16;
};

// A game, Session's loop and the GPU they share, in steps of
// 0.1 ms on a 120 Hz display. play() above gets every game frame; here they are
// replaced as in the reader: two held, a third that newer ones replace. The
// third comes in when a new frame arrives or Session looks for it.
Kept keepUp(double fps, const Load& load, bool uncapped, bool control, bool force, const Run& run = {}) {
    constexpr int64_t kStep = 100000, R = 8333333, kStart = 1000000000LL;
    const int64_t kEnd = kStart + run.seconds * 1000000000LL;
    std::mt19937 random(7);
    std::uniform_real_distribution<double> uneven(-run.jitter / 2, run.jitter / 2);
    int64_t tick = kStart, hitch = kStart + 20000000000LL;
    struct Job { int64_t left; int id; };
    struct Game { int64_t stamp, done; };
    std::deque<Job> ours, theirs;
    std::vector<Game> game;
    std::vector<int64_t> presented;  // when each present had been drawn, 0 = not yet
    std::deque<int> held;
    int waiting = -1, leftOut = 0;
    int64_t now = kStart, nextGame = now, prev = 0, apart = 0;
    const int64_t period = int64_t(1e9 / fps);
    bool turn = false;
    const auto take = [&](int id) {
        const int64_t last = held.empty() ? prev : game[size_t(held.back())].stamp;
        if (last > 0 && game[size_t(id)].stamp - last < apart) ++leftOut;
        else held.push_back(id);
    };
    const auto collect = [&] {
        if (waiting < 0 || held.size() >= 2) return;
        take(waiting);
        waiting = -1;
    };
    const auto done = [&](int id) { return game[size_t(id)].done > 0 && game[size_t(id)].done <= now; };
    const auto step = [&] {
        if (now >= nextGame && theirs.size() < 3) {
            const int id = int(game.size());
            game.push_back({now, 0});
            theirs.push_back({int64_t(load.game * 1e6), id});
            waiting = id;
            collect();
            tick = std::max(tick + period, now);
            if (run.hitchMs > 0 && now >= hitch) {
                tick += int64_t(run.hitchMs * 1e6);
                theirs.push_back({int64_t(run.hitchMs * 1e6) / 2, -1});
                hitch += 20000000000LL;
            }
            nextGame = tick + int64_t(uneven(random) * double(period));
        }
        now += kStep;
        for (int64_t left = kStep; left > 0 && (!ours.empty() || !theirs.empty());) {
            const bool mine = !ours.empty() && (load.first || theirs.empty() || turn);
            std::deque<Job>& queue = mine ? ours : theirs;
            const int64_t used = std::min(left, queue.front().left);
            queue.front().left -= used;
            left -= used;
            if (queue.front().left > 0) continue;
            const int id = queue.front().id;
            if (!mine && id >= 0) game[size_t(id)].done = now + int64_t(load.late * 1e6);
            else if (!mine) {}
            else if (id >= 0) presented[size_t(id)] = now;
            queue.pop_front();
            turn = !mine;
        }
    };
    const auto until = [&](int64_t time) { while (now < time) step(); };
    // A swap waits while four frames are unfinished.
    const auto show = [&](double ms) {
        const size_t id = presented.size();
        presented.push_back(0);
        ours.push_back({int64_t(ms * 1e6), int(id)});
        until(now + 300000);
        while (id >= 4 && presented[id - 4] == 0) step();
    };
    Playout playout;
    KeepUp keep;
    RealOnly realOnly;
    const int refreshes = std::max(1, int(std::lround(double(period) / double(R))));  // of the display, a game frame
    const int displayed = std::min(run.multiplier, refreshes);
    const bool more = run.multiplier > refreshes;
    std::vector<std::pair<int, double>> pictures;  // present, game time it shows
    size_t seen = 0;
    double measured = 0;  // the game's frame period, as Session measures it
    int taken = 0, pairs = 0, real = 0, generated = 0, changes = 0, last = 0;
    double span = 0, delay = 0;
    while (now < kEnd) {
        collect();
        while (held.empty() || !done(held.front())) step();
        while (held.size() >= 2 && playout.missed(game[size_t(held.front())].stamp, now, measured) && done(held[1]))
            held.pop_front();
        const Game frame = game[size_t(held.front())];
        held.pop_front();
        until(now + 700000);
        ours.push_back({800000, -1});
        const int64_t before = prev;
        prev = frame.stamp;
        const int lost = int(game.size() - seen) - 1 - leftOut;
        for (; seen < game.size(); ++seen)
            measured = updatePeriod(measured, seen > 0 ? game[seen - 1].stamp : 0, game[seen].stamp, 250000000LL);
        leftOut = 0;
        if (before == 0) continue;
        ++taken;
        if (control && realOnly.update(measured, R)) {
            apart = int64_t(RealOnly::kApart * R);
            collect();
            ++real;
            pictures.push_back({int(presented.size()), double(frame.stamp)});
            const int64_t target = realOnly.next(now, R, R);
            delay += double(target - frame.stamp) / 1e6;
            ++pairs;
            show(load.draw / 2);
            until(target - R);
            continue;
        }
        const int level = keep.level, highest = uncapped ? KeepUp::kMostExtra : 0;
        if (run.forceAt >= 0) force = now >= kStart + run.forceAt * 1000000000LL;
        const bool startOver = control && keep.update(lost, displayed, measured, highest, force, more);
        if (keep.level != level && now > kStart + 60000000000LL) ++changes;
        const KeepUp::Plan plan = control ? keep.plan(displayed, highest, force, more)
                                          : KeepUp::Plan{displayed, 1, highest, true};
        apart = plan.stride > 1 ? int64_t((plan.stride - 0.5) * measured) : 0;
        collect();
        if (startOver || !plan.generate) {
            ++real;
            pictures.push_back({int(presented.size()), double(frame.stamp)});
            show(load.draw / 2);
            playout.restart();
            continue;
        }
        ours.push_back({int64_t(load.analysis * 1e6), -1});
        const Playout::Batch batch = playout.plan(before, frame.stamp, frame.done, now, R, R);
        const bool every = plan.phases >= refreshes;
        const int shown = every ? batch.refreshes : std::min(plan.phases, batch.refreshes);
        const Extras extras = Extras::plan(every ? run.multiplier * plan.stride - shown : 0, shown, plan.extra);
        for (int n = 1; n <= shown; ++n) {
            const int64_t target = batch.realNs - (batch.refreshes - (n * batch.refreshes + shown / 2) / shown) * R;
            until(target - Playout::kAheadRefreshes * R);
            if (n < shown && now > target - R) continue;
            const int parts = extras.frames(n, shown);
            if (n < shown) generated += parts;
            if (n < shown && now >= kEnd - run.tail * 1000000000LL) last += parts;
            pictures.push_back({int(presented.size()), double(before) + double(n) / shown * double(frame.stamp - before)});
            show(n == shown ? load.draw / 2 : load.draw * parts);
        }
        ++pairs;
        span += double(frame.stamp - before) / 1e6;
        delay += double(std::max(batch.realNs, now) - frame.stamp) / 1e6;
    }
    const double took = double(now - kStart) / 1e9;
    double jump = 0, shownTime = 0;
    for (const auto& [id, time] : pictures) {
        if (presented[size_t(id)] < kStart + 2000000000LL) continue;
        if (shownTime > 0) jump = std::max(jump, time - shownTime);
        shownTime = time;
    }
    return {double(game.size()) / took, taken / took, span / std::max(1, pairs), delay / std::max(1, pairs),
            generated / took, double(real) / taken, 60.0 * changes / std::max(1.0, took - 60), double(last) / run.tail, jump / 1e6};
}

}  // namespace

int main() {
    const double hz60 = 1e9 / 60.0;
    const double fps200 = 1e9 / 200.0;

    // Off, x1 or no frame pair: present the real frame at once.
    assert(planPhases(1, hz60, 0, true).phases == 1);
    assert(planPhases(2, hz60, 0, false).phases == 1);
    assert(planPhases(2, hz60, 0, false).stepNs == 0);

    // The game is never paced to the display: a 200 fps game with x2 gets
    // two frames per real frame, 2.5 ms apart (400 fps).
    PhasePlan plan = planPhases(2, fps200, 0, true);
    assert(plan.phases == 2);
    assert(plan.stepNs == int64_t(fps200 / 2));

    // Every multiplier applies in full, spread over the game's period.
    for (int m : {2, 4, 8, 16})
        for (double period : {1e6, fps200, hz60, 1e9 / 24.0, 1e9 / 10.0}) {
            plan = planPhases(m, period, 0, true);
            assert(plan.phases == m);
            assert(plan.stepNs == int64_t(period / m));
        }

    // A frame cap longer than the measured period spaces the phases by the cap.
    plan = planPhases(4, fps200, int64_t(1e9 / 40.0), true);
    assert(plan.phases == 4);
    assert(plan.stepNs == int64_t((1e9 / 40.0) / 4));

    // No period known yet: all phases at once.
    plan = planPhases(2, 0.0, 0, true);
    assert(plan.phases == 2);
    assert(plan.stepNs == 0);

    // Phase budget: a lone skip (uneven game frame timing) changes nothing.
    PhaseBudget budget;
    assert(budget.update(8, 0) == 8);
    for (int i = 0; i < 100; ++i) assert(budget.update(8, i % 15 == 0 ? 1 : 0) == 8);
    // Repeated skips drop it by one at a time.
    PhaseBudget busy;
    busy.update(8, 0);
    assert(busy.update(8, 1) == 8);
    assert(busy.update(8, 1) == 8);
    assert(busy.update(8, 1) == 7);
    // Never below x2 while frame generation is on.
    for (int i = 0; i < 300; ++i) assert(busy.update(8, 1) >= 2);
    assert(busy.update(8, 1) == 2);
    // It recovers one step per kRecovery clean frames, up to the request.
    int phases = 0;
    for (int i = 0; i < PhaseBudget::kRecovery; ++i) phases = busy.update(8, 0);
    assert(phases == 3);
    for (int i = 0; i < 10 * PhaseBudget::kRecovery; ++i) phases = busy.update(8, 0);
    assert(phases == 8);
    // A raise that does not hold doubles the wait before the next one.
    PhaseBudget swing;
    swing.update(4, 0);
    auto dropOnce = [&](PhaseBudget& b) { for (int i = 0; i < PhaseBudget::kDropSkips; ++i) b.update(4, 1); };
    dropOnce(swing);                                   // 4 -> 3
    assert(swing.budget == 3);
    int waited = 0;
    while (swing.update(4, 0) != 4) ++waited;          // raise after the base wait
    assert(waited + 1 == PhaseBudget::kRecovery);
    dropOnce(swing);                                   // dropped right after the raise
    assert(swing.budget == 3 && swing.recovery == 2 * PhaseBudget::kRecovery);
    waited = 0;
    while (swing.update(4, 0) != 4) ++waited;
    assert(waited + 1 == 2 * PhaseBudget::kRecovery);
    for (int i = 0; i < 10; ++i) {                     // keeps swinging: the wait is capped
        dropOnce(swing);
        while (swing.update(4, 0) != 4) {}
    }
    assert(swing.recovery == PhaseBudget::kMaxRecovery);
    for (int i = 0; i < PhaseBudget::kCalm; ++i) swing.update(4, 0);  // a long calm resets it
    assert(swing.recovery == PhaseBudget::kRecovery);

    // A new request starts in full; x2 stays x2.
    assert(busy.update(3, 0) == 3);
    PhaseBudget two;
    for (int i = 0; i < 100; ++i) assert(two.update(2, 1) == 2);

    // Generated cap: only the in-between frames count, whatever the game's rate.
    {
        // In-between frames a second of a game at |fps|, |wanted| phases at most.
        auto generated = [](double fps, float capFps, int wanted, double jitter = 0.0) {
            GeneratedCap cap;
            std::mt19937 random(5);
            std::uniform_real_distribution<double> uneven(-jitter, jitter);
            const double period = 1e9 / fps;
            int total = 0;
            for (int i = 0; i < int(fps * 60); ++i) {
                const int most = cap.phases(capFps, period);
                const int phases = most > 0 ? std::min(wanted, most) : wanted;
                const int frames = std::min(phases - 1, cap.earn(int64_t(period * (1.0 + uneven(random))), period));
                cap.spend(frames);
                total += frames;
            }
            return total / 60.0;
        };
        auto near = [](double got, double want) { return std::fabs(got - want) <= want * 0.01 + 0.05; };
        assert(near(generated(30, 30, 2), 30));    // x2, not none
        assert(near(generated(30, 10, 2), 10));    // every third pair
        assert(near(generated(30, 10, 16), 10));   // whatever the multiplier
        assert(near(generated(30, 60, 4), 60));
        assert(near(generated(60, 30, 2), 30));    // every second pair
        assert(near(generated(90, 60, 2), 60));
        assert(near(generated(60, 120, 2), 60));   // the multiplier is the limit
        assert(near(generated(30, 0, 4), 90));     // no cap
        assert(near(generated(30, 30, 2, 0.3), 30));
        assert(near(generated(30.8, 30, 2), 30.8));  // no gap for a game a little faster
        GeneratedCap few, off;
        few.phases(10, 1e9 / 40);
        off.phases(0, 1e9 / 40);
        assert(few.fills(1) && !few.fills(2) && off.fills(8));
        few.phases(80, 1e9 / 40);
        assert(few.fills(3) && !few.fills(4));
        for (double fps = 20; fps <= 144; fps += 3.7)
            for (float cap : {10.f, 30.f, 45.f, 60.f, 120.f})
                assert(generated(fps, cap, 16) <= cap * kCapSlack + 0.1);
    }
    // Frames per real frame within a rate.
    const double fps60 = 1e9 / 60.0, fps32 = 1e9 / 32.0;
    assert(capPhases(0, 0.f, fps60) == 0);            // no cap
    assert(capPhases(0, 120.f, 0.0) == 0);            // no period yet
    assert(capPhases(0, 120.f, fps60) == 2);          // 60 + 60
    assert(capPhases(0, 120.f, fps32) == 3);          // 32 + 64
    assert(capPhases(0, 120.f, 1e9 / 20.0) == 6);     // 20 + 100
    assert(capPhases(0, 120.f, 1e9 / 130.0) == 1);    // already above it: its own frame only
    assert(capPhases(0, 240.f, fps60) == 4);
    // Hysteresis at a boundary (120 / 60 = 2 phases).
    assert(capPhases(2, 120.f, 1e9 / 62.0) == 2);     // 1.94: stays at 2
    assert(capPhases(2, 120.f, 1e9 / 66.0) == 1);     // 1.82: drops
    assert(capPhases(1, 120.f, 1e9 / 60.0) == 2);     // 60 fps after a fast stretch: x2 again
    assert(capPhases(0, 120.f, 1e9 / 62.5) == 2);     // 60 fps game between frames: still x2
    assert(capPhases(1, 120.f, 1e9 / 61.5) == 1);     // just past the boundary: stays
    assert(capPhases(1, 120.f, 1e9 / 56.0) == 2);     // 2.14: back up

    // Load guard: a rise that slows the game is undone and held off.
    {
        LoadGuard guard;
        const double p58 = 1e9 / 58.0, p29 = 1e9 / 29.0, p20 = 1e9 / 20.0;
        assert(guard.update(2, p58) == 2);
        assert(guard.update(4, p29) == 4);                       // the game slowed on its own: rise
        constexpr int kJudged = LoadGuard::kSettle + LoadGuard::kConfirm;
        for (int i = 0; i < kJudged - 2; ++i) assert(guard.update(4, p20) == 4);
        assert(guard.update(4, p20) == 2);                       // 20 fps after it: back to x2
        assert(guard.trips == 1);
        for (int i = 0; i < LoadGuard::kHold - 1; ++i) assert(guard.update(4, p29) == 2);  // held
        assert(guard.update(4, p29) == 4);                       // tried again after the hold
        for (int i = 0; i < kJudged - 1; ++i) guard.update(4, p20);
        assert(guard.trips == 2 && guard.held == 2 * LoadGuard::kHold);  // for longer each time
        LoadGuard fine;
        assert(fine.update(2, p58) == 2);
        assert(fine.update(4, p29) == 4);
        for (int i = 0; i < 200; ++i) assert(fine.update(4, p29) == 4);   // no slowdown: kept
        // One slow moment, wherever it falls, stops nothing.
        for (int start = 0; start < kJudged; ++start) {
            LoadGuard moment;
            moment.update(1, p29);
            moment.update(2, p29);
            for (int i = 0; i < 200; ++i)
                assert(moment.update(2, i >= start && i < start + 20 ? p20 : p29) == 2);
            assert(moment.trips == 0);
        }
        // A game that stays as slow without them was not slowed by them.
        LoadGuard own;
        own.update(1, p29);
        own.update(2, p29);
        for (int i = 0; i < kJudged; ++i) own.update(2, p20);
        assert(own.trips == 1 && own.held > 0);
        int stopped = 0;
        for (int i = 0; i < 1000; ++i) stopped += own.update(2, p20) == 1;
        assert(stopped < LoadGuard::kSettle && own.trips == 1);
        // The slowdown that feeds itself: the longer it lasts, the rarer the retries.
        LoadGuard spiral;
        spiral.update(1, p58);
        int phases = 1, generated = 0;
        for (int i = 0; i < 20000; ++i) {
            phases = spiral.update(4, phases > 1 ? p20 : p58);
            generated += phases > 1;
        }
        assert(generated < 1000);
    }

    // Vsync targets: nearest refresh, each present on its own refresh.
    const int64_t P = 8333333, ref = 1000000000;
    assert(vsyncTarget(ref + 5 * P + 100, 0, P, 0) == 0);              // no grid
    assert(vsyncTarget(ref + 5 * P + 100, ref, P, 0) == ref + 5 * P);  // nearest
    assert(vsyncTarget(ref + 5 * P + P / 2 + 1, ref, P, 0) == ref + 6 * P);
    assert(vsyncTarget(ref + 5 * P, ref, P, ref + 5 * P) == ref + 6 * P);  // not the same refresh
    assert(vsyncTarget(ref + 5 * P, ref, P, ref + 9 * P) == ref + 5 * P);  // far ahead: no chaining
    assert(vsyncTarget(ref - 3 * P, ref, P, 0) == ref - 3 * P);            // grid extends backwards

    // Batch start continues the timeline, otherwise starts now.
    const int64_t step = 8333333;
    assert(batchStart(0, step, 1000) == 1000);
    assert(batchStart(1000, 0, 5000) == 5000);
    assert(batchStart(100000000, step, 100000000 + 1000) == 100000000 + step);
    assert(batchStart(100000000, step, 100000000 + 3 * step) == 100000000 + 3 * step);  // late: no burst
    assert(batchStart(100000000 + 5 * step, step, 100000000) == 100000000);           // far ahead: reset

    // Period smoothing.
    assert(updatePeriod(0.0, 0, 1000, 250000000) == 0.0);
    assert(updatePeriod(0.0, 1000, 1000 + 16000000, 250000000) == 16000000.0);
    assert(updatePeriod(16000000.0, 1000, 1000 + 20000000, 250000000) == 17000000.0);
    assert(updatePeriod(16000000.0, 1000, 1000 + 500000000, 250000000) == 16000000.0);  // pause ignored
    assert(updatePeriod(16000000.0, 2000, 1000, 250000000) == 16000000.0);              // out of order

    // Game first. A game at 60 fps on its own that frame generation slows,
    // by less with each in-between frame fewer.
    {
        auto run = [](GameFirst& first, int wanted, int frames, auto gamePeriod) {
            GameFirst::Plan last{0};
            for (int i = 0; i < frames; ++i) last = first.update(wanted, gamePeriod(last));
            return last;
        };
        const double own = 1e9 / 60.0;
        // The first frames measure the game alone: no generation.
        GameFirst first;
        for (int i = 0; i < GameFirst::kProbeFrames; ++i) assert(first.update(4, own).phases == 1);
        assert(std::abs(first.baseline - own) < 1.0);
        assert(first.update(4, own).phases == 4);
        // No slowdown: full quality stays.
        GameFirst calm;
        GameFirst::Plan plan = run(calm, 4, 1000, [&](GameFirst::Plan) { return own; });
        assert(plan.phases == 4 && calm.stepsDown == 0);
        // Generation costs the game in proportion to the in-between frames:
        // it steps down until the game is within 8%.
        auto cost = [&](GameFirst::Plan p) {
            if (p.phases <= 1) return own;
            return own * (1.0 + 0.05 * (p.phases - 1));  // x4: 15% slower, x2: 5%
        };
        GameFirst slowed;
        plan = run(slowed, 4, 1700, cost);
        assert(cost(plan) <= own * GameFirst::kSlowdown);
        assert(plan.phases >= 2);
        assert(slowed.stepsDown > 0);
        // It settles: over the next while it moves rarely.
        const int moves = slowed.stepsDown + slowed.stepsUp;
        run(slowed, 4, 1000 - GameFirst::kProbeFrames, cost);  // stays short of the next probe
        assert(slowed.stepsDown + slowed.stepsUp - moves <= 4);
        // Never below x2, however slow.
        GameFirst heavy;
        plan = run(heavy, 8, 3000, [&](GameFirst::Plan p) { return p.phases > 1 ? own * 3.0 : own; });
        assert(plan.phases == 2);
        // The baseline is measured again after kReprobeFrames real frames.
        GameFirst again;
        run(again, 4, GameFirst::kProbeFrames + GameFirst::kReprobeFrames - 1, [&](GameFirst::Plan) { return own; });
        assert(again.probes == 1 && again.update(4, own).phases == 1);
        for (int i = 1; i < GameFirst::kProbeFrames; ++i) assert(again.update(4, own).phases == 1);
        assert(again.probes == 2 && again.update(4, own).phases == 4);
        // A lower multiplier keeps the step in range.
        GameFirst lower;
        run(lower, 8, 3000, [&](GameFirst::Plan p) { return p.phases > 1 ? own * 3.0 : own; });
        assert(lower.update(3, own * 3.0).phases >= 2);
        assert(lower.step <= GameFirst::maxStep(3));
    }

    // Research H3 (camera turn at low game fps): a smoothed real-frame period
    // lags a jittery 10 fps source, so the generated phases are shown at times
    // that do not match the interval they interpolate. With x12 and +-30%
    // jitter the RMS timing error is several milliseconds; pacing from the
    // real pair interval is exact. These values are cited in
    // framegen/research-camera-turn.md.
    {
        std::mt19937 rng(1234);
        std::uniform_real_distribution<double> jitter(-0.30, 0.30);
        const double T = 100e6;
        const int m = 12, N = 2000;
        double period = 0.0, eSm = 0.0, eReal = 0.0, maxSm = 0.0;
        int64_t prev = 1000;
        int n = 0;
        for (int i = 0; i < N; ++i) {
            const int64_t now = prev + int64_t(std::llround(T * (1.0 + jitter(rng))));
            const double interval = double(now - prev);
            period = updatePeriod(period, prev, now, 1e9);
            for (int k = 1; k < m; ++k) {
                const double phase = double(k) / m;
                const double errSm = phase * (interval - m * (period / m)) / 1e6;
                const double errReal = phase * (interval - m * (interval / m)) / 1e6;
                eSm += errSm * errSm;
                eReal += errReal * errReal;
                maxSm = std::fmax(maxSm, std::fabs(errSm));
                ++n;
            }
            prev = now;
        }
        assert(eReal < 1e-9);
        assert(std::sqrt(eSm / n) > 5.0 && std::sqrt(eSm / n) < 15.0);
        assert(maxSm > 20.0 && maxSm < 45.0);
    }

    // Research H4 (path model): over one accelerating pair the linear pixel
    // path misses the true position by up to 0.075 interpolation units, while
    // a cubic that matches both endpoint velocities is exact. With +-20%
    // velocity estimation error the cubic is only a little better than linear,
    // so the path model needs reliable velocities (a camera rotation fit), not
    // noisy per-block vectors.
    {
        auto d = [](double t) { return t + 0.3 * t * t; };
        auto v = [](double t) { return 1.0 + 0.6 * t; };
        const double p0 = d(0.0), p1 = d(1.0), v0 = v(0.0), v1 = v(1.0);
        auto hermite = [&](double t, double a0, double a1) {
            const double t2 = t * t, t3 = t2 * t;
            return (2 * t3 - 3 * t2 + 1) * p0 + (t3 - 2 * t2 + t) * a0 +
                   (-2 * t3 + 3 * t2) * p1 + (t3 - t2) * a1;
        };
        double lin = 0, exact = 0, noisy = 0;
        for (double t : {0.25, 0.5, 0.75}) {
            lin = std::fmax(lin, std::fabs(p0 + (p1 - p0) * t - d(t)));
            exact = std::fmax(exact, std::fabs(hermite(t, v0, v1) - d(t)));
            noisy = std::fmax(noisy, std::fabs(hermite(t, v0 * 1.20, v1 * 0.80) - d(t)));
        }
        assert(lin > 0.05);
        assert(exact < 1e-9);
        assert(noisy < lin);
        assert(std::fabs((p1 - p0) - v1) > 0.2);  // linear slope jumps at the boundary
    }
    // Playout: the presenter's loop against Android's queue. A burst of the
    // same frames shows the first few and the last; one frame per refresh at a
    // constant delay shows them all.
    {
        std::vector<int64_t> steady15, steady30, steady60, uneven15, uneven22;
        std::mt19937 random(7);
        const auto between = [&](double low, double high) { return std::uniform_real_distribution<double>(low, high)(random); };
        for (double t = 1e9; t < 13e9; t += 1e9 / 15) steady15.push_back(int64_t(t));
        for (double t = 1e9; t < 9e9; t += 1e9 / 30) steady30.push_back(int64_t(t));
        for (double t = 1e9; t < 6e9; t += 1e9 / 60) steady60.push_back(int64_t(t));
        for (double t = 1e9; t < 13e9; t += between(48e6, 86e6)) uneven15.push_back(int64_t(t));
        for (double t = 1e9; t < 13e9; t += between(30e6, 62e6)) uneven22.push_back(int64_t(t));

        const Shown burst = play(steady15, 20e6, 10e6, 1.8e6, 1.4, true);
        std::printf("burst 15 fps: new %.0f%%, biggest step %.1f refreshes\n", 100 * burst.fresh, burst.biggest);
        assert(burst.fresh < 0.5 && burst.biggest > 3.0);
        // The compositor decides 1.4 or 2 refreshes ahead; the GPU is quick or
        // shared with a game that fills it.
        for (double ahead : {1.4, 2.0}) {
            const Shown even = play(steady15, 20e6, 10e6, 1.8e6, ahead, false);
            assert(even.fresh > 0.99 && even.biggest < 1.05);
            const Shown full = play(steady60, 12e6, 9e6, 1.5e6, ahead, false);
            assert(full.fresh > 0.99 && full.biggest < 1.05);
            for (const auto* game : {&uneven15, &uneven22}) {
                const Shown shown = play(*game, 20e6, 10e6, 1.8e6, ahead, false);
                std::printf("uneven, compositor %.1f ahead: new %.0f%%, biggest step %.1f refreshes, delay %.0f ms\n", ahead,
                            100 * shown.fresh, shown.biggest, shown.delayMs);
                assert(shown.fresh > 0.93 && shown.biggest < 2.6 && shown.delayMs < 170);
            }
            const Shown slow = play(uneven15, 35e6, 18e6, 3e6, ahead, false);
            std::printf("slow GPU: new %.0f%%, biggest step %.1f refreshes, delay %.0f ms\n", 100 * slow.fresh, slow.biggest,
                        slow.delayMs);
            assert(slow.fresh > 0.85);
            // The presenter needs some CPU time to take a pair in: no refresh
            // is given up for it.
            for (double take : {3e6, 6e6}) {
                const Shown fast = play(steady60, 12e6, 9e6, 1.5e6, ahead, false, take);
                const Shown half = play(steady30, 20e6, 9e6, 1.5e6, ahead, false, take);
                std::printf("%.0f ms to take a pair in: generated %.0f/s at 60 fps, %.0f/s at 30 fps\n", take / 1e6,
                            fast.generated, half.generated);
                assert(fast.generated > 55 && half.generated > 85);
            }
            // Frames beyond the display's rate, x16: more are drawn. Where the
            // GPU has room no refresh loses its picture for them; KeepUp finds
            // out where it has.
            for (double draw : {1.8e6, 3e6}) {
                for (const auto* game : {&steady15, &steady30, &steady60}) {
                    const Shown plain = play(*game, 12e6, 9e6, draw, ahead, false);
                    const Shown some = play(*game, 12e6, 9e6, draw, ahead, false, 0, 16, 1);
                    const Shown most = play(*game, 12e6, 9e6, draw, ahead, false, 0, 16, KeepUp::kMostExtra);
                    std::printf("%.1f ms a frame: generated %.0f/s, one extra %.0f/s, three %.0f/s; new %.0f%%, %.0f%%, %.0f%%\n",
                                draw / 1e6, plain.generated, some.generated, most.generated, 100 * plain.fresh,
                                100 * some.fresh, 100 * most.fresh);
                    assert(plain.generated <= some.generated && some.generated <= most.generated);
                    assert(game == &steady60 || some.fresh > plain.fresh - 0.03);
                    assert(game == &steady60 || most.generated > 150);
                }
            }
        }

        // Frames shown in order: a late one does not leave all after it late.
        for (const double ms : {28.4, 34.0, 39.0}) {
            std::mt19937 random(3);
            std::uniform_real_distribution<double> part(0.6, 1.4);
            std::vector<int64_t> stamps{1000000000LL};
            while (stamps.back() < 61000000000LL) stamps.push_back(stamps.back() + int64_t(ms * 1e6 * part(random)));
            for (const double ahead : {1.4, 2.0}) {
                const Shown shown = play(stamps, 28e6, 5e6, 1.9e6, ahead, false, 0.7e6, 0, 0, true);
                std::printf("in order, %.0f ms a game frame, compositor %.1f ahead: late %.0f%%, start %.1f ms, delay %.0f ms, %d pictures repeated in a minute\n",
                            ms, ahead, 100 * shown.late, shown.startMs, shown.delayMs, shown.held);
                assert(shown.late < 0.15 && shown.delayMs < 65 + ms && shown.held < 15);
            }
        }

        // Guessing ahead: a real frame is seen up to half a game frame sooner,
        // nothing else changes, and the picture does not step back.
        for (const bool inOrder : {false, true}) {
            for (const auto* game : {&steady15, &steady30, &steady60, &uneven22, &uneven15}) {
                const Shown plain = play(*game, 12e6, 5e6, 1.5e6, 1.4, false, 0, 0, 0, inOrder);
                const Shown sooner = play(*game, 12e6, 5e6, 1.5e6, 1.4, false, 0, 0, 0, inOrder, true);
                std::printf("guessing ahead, %zu frames, in order %d: real frame after %.0f ms, %.0f without; new %.0f%%, %.0f%% without; back %.2f%%\n",
                            game->size(), inOrder, sooner.realMs, plain.realMs, 100 * sooner.fresh, 100 * plain.fresh, 100 * sooner.back);
                const double frameMs = double(game->back() - game->front()) / 1e6 / double(game->size() - 1);
                assert(sooner.realMs < plain.realMs - 0.3 * frameMs && sooner.realMs > plain.realMs - 0.6 * frameMs);
                assert(sooner.delayMs < plain.delayMs - 0.3 * frameMs);
                assert(sooner.fresh > plain.fresh - 0.03 && sooner.back < 0.005 && plain.back == 0);
                for (size_t turns : {1, 2, 5, 13}) {
                    const Shown both = play(*game, 12e6, 5e6, 1.5e6, 1.4, false, 0, 0, 0, inOrder, true, turns);
                    assert(both.fresh > plain.fresh - 0.03 && both.back < 0.005);
                }
            }
        }

        // Extra frames: none asked for or no room; never on the first refresh
        // while others can take them, nor on the real frame's unless it is alone.
        assert(Extras::plan(0, 8, 3).count == 0);
        assert(Extras::plan(8, 1, 3).count == 3 && Extras::plan(1, 1, 3).count == 1);
        assert(Extras::plan(1, 1, 3).frames(1, 1) == 2);
        // As many a refresh as Force needs for the whole multiplier.
        for (int phases = 2; phases <= 16; ++phases)
            for (int shown = 1; shown <= 8; ++shown) {
                const Extras all = Extras::plan(phases - shown, shown, Extras::needed(phases, shown));
                int frames = 0;
                for (int frame = 1; frame <= shown; ++frame) frames += all.frames(frame, shown);
                assert(frames == std::max(phases, shown));
            }
        assert(Extras::plan(8, 8, 0).count == 0);
        const Extras extras = Extras::plan(7, 9, 3);
        int drawn = 0;
        for (int frame = 1; frame <= 9; ++frame) drawn += extras.frames(frame, 9);
        assert(extras.count == 7 && drawn == 16);
        assert(extras.frames(1, 9) == 1 && extras.frames(9, 9) == 1);
        assert((Extras{3, 4}.frames(1, 2) == 4 && Extras{9, 4}.frames(1, 2) == 4));

        // Merged frames: evenly over the shutter, around their refresh, or up to the real frame
        // where the game fills the display, each at a moment of its own.
        for (const float shutter : {0.1f, 0.5f, 1.f})
            for (int parts = 1; parts <= 16; ++parts) {
                float around = 0.f;
                for (int part = 1; part <= parts; ++part) {
                    around += Extras::mergeOffset(part, parts, shutter, false);
                    const float before = Extras::mergeOffset(part, parts, shutter, true);
                    const float expected = shutter * float(part - parts) / float(parts);
                    assert(std::fabs(before - expected) < 1e-5f);
                    // Between the two game frames of a pair with one refresh, never past the newest.
                    const float t = Slots(1, 1, Lead{}, 8333333, 8333333).phase(1, before);
                    assert(t > 0.f && t <= 1.f && (part == parts || t < 1.f));
                }
                assert(std::fabs(around) < 1e-4f);
            }
        assert(Extras::fills(1e9 / 120, 8333333) && Extras::fills(1e9 / 144, 8333333));
        assert(!Extras::fills(1e9 / 100, 8333333) && !Extras::fills(1e9 / 60, 8333333) && !Extras::fills(0, 8333333));

        // A pause starts over and leaves no extra delay behind.
        const int64_t R = 8333333;
        Playout playout;
        int64_t stamp = 1000000000LL, before = 0, last = 0;
        for (int n = 0; n < 200; ++n) {
            const int64_t previous = stamp;
            stamp += n == 100 ? 900000000LL : 66666667LL;
            const auto batch = playout.plan(previous, stamp, stamp + 20000000, stamp + 20000000, 5, R);
            assert(batch.refreshes >= 1 && batch.realNs - (batch.refreshes - 1) * R > last);
            assert((batch.realNs - 5) % R == 0);
            assert(n != 100 || batch.refreshes == 1);
            last = batch.realNs;
            if (n == 99) before = batch.realNs - stamp;
        }
        assert(std::llabs((last - stamp) - before) <= R);
        // Late first frames raise the start, once per kLateFirsts, to a limit;
        // a long calm lowers it again.
        const int64_t start = playout.startNs;
        for (int n = 0; n < Playout::kLateFirsts; ++n) playout.firstShown(true, R);
        assert(playout.startNs == start + R / 4);
        for (int n = 0; n < 100; ++n) playout.firstShown(true, R);
        assert(playout.startNs == 3 * R + R * 3 / 4);
        for (int n = 0; n < 10 * Playout::kMaxCalm; ++n) playout.firstShown(false, R);
        assert(playout.startNs < 3 * R + R * 3 / 4 && playout.startNs >= 2 * R);
        // A game faster than the display: a frame a refresh at most.
        Playout fast;
        last = 0;
        for (int n = 1; n < 300; ++n) {
            const auto batch = fast.plan(n * 5000000LL, (n + 1) * 5000000LL, (n + 1) * 5000000LL, (n + 1) * 5000000LL, 0, R);
            assert(batch.realNs > last);
            last = batch.realNs;
        }
    }

    // CameraMotion: two pairs in a row turn it on, a while without motion off.
    {
        const int64_t pair = 33333333;
        CameraMotion camera;
        int64_t stamp = 1000000000;
        const auto next = [&](float still) { return camera.add(still, stamp += pair), camera.at(stamp); };
        assert(!camera.at(stamp) && !next(1.f) && !next(0.1f) && !next(1.f));  // a scene cut
        assert(!next(0.3f) && next(0.3f) && next(0.8f));
        for (int n = 0; n < 8; ++n) assert(next(1.f));  // a pause between two swipes
        assert(next(0.3f));
        for (int n = 0; n < 12; ++n) assert(next(1.f) == (n < 9));
        // In between it goes on as it was.
        for (int n = 0; n < 60; ++n) assert(!next(0.8f));
        assert(!next(0.5f) && next(0.5f));
        for (int n = 0; n < 60; ++n) assert(next(0.8f));
        // Nothing heard: the GPU is behind, or no pair was analysed.
        assert(camera.at(stamp + CameraMotion::kHoldNs - 1) && !camera.at(stamp + CameraMotion::kHoldNs));
        // A game that shows every picture twice.
        for (int n = 0; n < 60; ++n) assert(!next(n % 2 ? 1.f : 0.3f));
    }

    // Lead and Slots: how far ahead, and what each frame of a pair shows.
    {
        const auto refreshes = [](double fps, double hz) {
            Lead lead;
            for (int n = 0; n < 40; ++n) lead.plan(true, true, 1e9 / fps, int64_t(1e9 / hz), 100);
            return lead.refreshes;
        };
        assert(refreshes(60, 60) == 0 && refreshes(45, 60) == 0 && refreshes(30, 60) == 1 && refreshes(20, 60) == 1);
        assert(refreshes(60, 120) == 1 && refreshes(40, 120) == 1 && refreshes(30, 120) == 2 && refreshes(20, 120) == 3);
        assert(refreshes(120, 120) == 0 && refreshes(10, 60) == 3);
        // Off, or a pair of one refresh: none. A rate at a boundary does not
        // switch it back and forth.
        const int64_t R = 8333333;
        Lead lead;
        const auto next = [&](bool on, double periodNs, int spread) { return lead.plan(on, true, periodNs, R, spread), lead.refreshes; };
        assert(next(false, 33e6, 4) == 0 && next(true, 33.3e6, 4) == 2 && lead.before == 0 && next(true, 33.3e6, 1) == 0 && lead.before == 2);
        assert(next(true, 33.3e6, 2) == 1 && next(true, 30.4e6, 4) == 2 && next(true, 30.1e6, 4) == 2);
        assert(next(true, 28e6, 4) == 1 && next(true, 30.4e6, 4) == 1 && next(false, 33.3e6, 4) == 0);
        // A camera that stands still takes the lead away for as long as it
        // does, also from a rate that would not get it anew.
        assert(next(true, 17e6, 2) == 1 && next(true, 15.5e6, 2) == 1);
        lead.plan(true, false, 15.5e6, R, 2);
        assert(lead.refreshes == 0 && lead.before == 1 && next(true, 15.5e6, 2) == 1 && lead.before == 0);
        for (int spread = 1; spread <= 24; ++spread) {
            for (int shown = 1; shown <= spread; ++shown) {
                for (int before = 0; before <= 4; ++before) {
                    for (int ahead = 0; ahead < std::min(spread, 13); ++ahead) {
                        Lead lead;
                        lead.before = before;
                        lead.refreshes = ahead;
                        // Two game frames a little nearer than the refreshes they get.
                        const Slots slots(spread, shown, lead, R, int64_t(R * (spread - 0.4)));
                        int reals = 0, places = 0;
                        float last = std::min(1.f, before / (spread - 0.4f));
                        for (int frame = 1; frame <= shown; ++frame) {
                            const int refresh = slots.refresh(frame);
                            const float phase = slots.phase(frame);
                            assert(refresh > (frame > 1 ? slots.refresh(frame - 1) : 0) && refresh <= spread);
                            assert(phase >= last - 1e-5f && phase <= 2.f);
                            assert(slots.real(frame) == (refresh == spread - ahead) && (!slots.real(frame) || std::fabs(phase - 1.f) < 1e-5f));
                            assert((phase > 1.f + 1e-5f) == (refresh > spread - ahead));
                            if (ahead == 0) assert(refresh == (frame * spread + shown / 2) / shown);
                            if (ahead == 0 && before == 0) assert(phase == float(refresh) * (1.f / float(spread)));
                            reals += slots.real(frame);
                            places += slots.place(frame);
                            last = phase;
                        }
                        assert(reals == 1 && places == shown * (shown + 1) / 2);
                    }
                }
            }
        }
        // One pair ends where the next one starts, however uneven: 30 fps on
        // 120 Hz, the second pair with a refresh less than its time.
        lead = Lead{};
        for (int n = 0; n < 3; ++n) lead.plan(true, true, 33.3e6, R, 4);
        const Slots first(4, 4, lead, R, 4 * R), second(3, 3, lead, R, 4 * R);
        assert(first.phase(4) == 1.5f && second.start == 0.5f && second.phase(1) == 1.f && second.phase(3) == 1.5f);
    }

    // KeepUp: the levels, and what a lost game frame does.
    {
        constexpr int kExtra = KeepUp::kMostExtra;
        const auto plan = [](int level, int phases, double periodMs) { return KeepUp::planFor(level, phases, periodMs * 1e6, kExtra, false); };
        const auto forced = [](int level, int phases, double periodMs, int highest) {
            return KeepUp::planFor(level, phases, periodMs * 1e6, highest, true);
        };
        assert(plan(2, 4, 33.3).extra == 2 && plan(2, 4, 33.3).phases == 4);
        assert(plan(-1, 8, 66.7).phases == 4 && plan(-2, 8, 66.7).phases == 2 && !plan(-3, 8, 66.7).generate);
        assert(plan(-1, 4, 33.3).phases == 2 && !plan(-2, 4, 33.3).generate);
        assert(plan(-1, 2, 16.7).stride == 2 && plan(-2, 2, 16.7).stride == 3 && !plan(-3, 2, 16.7).generate);
        assert(!plan(-1, 1, 8.3).generate);  // as fast as the display
        // Force: half the pairs from the start where extra frames are allowed.
        assert(forced(3, 2, 16.7, kExtra).stride == 2 && forced(3, 2, 16.7, kExtra).extra == 3);
        assert(forced(0, 2, 16.7, 0).stride == 1 && forced(0, 4, 33.3, kExtra).stride == 1);
        for (const double periodMs : {8.3, 11.1, 16.7, 33.3, 66.7}) {
            const int phases = std::max(1, int(std::lround(periodMs / 8.33)));
            for (const int highest : {0, kExtra}) {
                const KeepUp::Plan least = forced(KeepUp::lowest(phases, periodMs * 1e6, highest, true), phases, periodMs, highest);
                assert(phases == 1 ? !least.generate : least.generate && least.phases == phases);
                assert(!KeepUp::planFor(KeepUp::lowest(phases, periodMs * 1e6, highest, false), phases, periodMs * 1e6, highest, false).generate);
            }
        }

        const double period = 1e9 / 60;
        KeepUp keep;
        int frames = 0;
        while (keep.level < KeepUp::kMostExtra) { keep.update(0, 2, period, kExtra, false); ++frames; }
        assert(std::fabs(frames * period - 3 * KeepUp::kRaiseNs) < 4 * period);
        // Frames that wait for the presenter and are then taken in.
        for (int i = 0; i < 1002; ++i) assert(!keep.update(i % 6 < 3 ? 1 : -1, 2, period, kExtra, false));
        // Lost ones: a level down each time.
        assert(!keep.update(3, 2, period, kExtra, false) && keep.update(3, 2, period, kExtra, false) && keep.level == kExtra - 1);
        assert(keep.update(6, 2, period, kExtra, false) && keep.level == kExtra - 2);
        // Only a drop soon after a raise makes the next one wait longer.
        assert(keep.raiseNs == KeepUp::kRaiseNs);
        while (keep.level < kExtra - 1) keep.update(0, 2, period, kExtra, false);
        // A multiplier within the display's rate: no extra frames, the waits stay.
        {
            KeepUp within = keep;
            within.raiseNs = 4 * KeepUp::kRaiseNs;
            within.update(0, 2, period, kExtra, false, false);
            assert(within.level == 0 && within.raiseNs == 4 * KeepUp::kRaiseNs);
            assert(within.plan(2, kExtra, true, false).stride == 1 && within.plan(2, kExtra, true).stride == 2);
        }
        assert(keep.update(6, 2, period, kExtra, false) && keep.raiseNs == 2 * KeepUp::kRaiseNs);
        for (int i = 0; i < 20; ++i) keep.update(6, 2, period, kExtra, false);
        assert(keep.level == -3 && !KeepUp::planFor(keep.level, 2, period, kExtra, false).generate);
        // Frames that only wait do not hold it down there.
        for (int i = 0; i < 100 + int(keep.raiseNs / period); ++i) assert(!keep.update(i % 2 ? -1 : 1, 2, period, kExtra, false));
        assert(keep.level > -3);
        // A cap at the display's rate: no extra frames.
        for (int i = 0; i < 100000; ++i) keep.update(0, 2, period, 0, false);
        assert(keep.level == 0 && keep.raiseNs == KeepUp::kRaiseNs);
    }
    // The game shares the GPU: with every frame the cap allows the presenter
    // falls behind it and interpolates between pictures far apart, late.
    {
        std::puts("fps, GPU ms (game, pair, frame), engine first: before / with KeepUp / with Force");
        for (const bool first : {false, true}) {
            for (const bool uncapped : {false, true}) {
                for (const double fps : {60.0, 30.0, 15.0}) {
                    for (const Load& cost : {Load{3, 9.5, 1.8, false}, Load{3, 9.5, 3, false}, Load{8, 9.5, 1.8, false}, Load{8, 9.5, 3, false}, Load{13, 9.5, 3, false}}) {
                        const Load load{cost.game, cost.analysis, cost.draw, first};
                        const Kept before = keepUp(fps, load, uncapped, false, false), after = keepUp(fps, load, uncapped, true, false),
                                   forced = keepUp(fps, load, uncapped, true, true);
                        std::printf("%2.0f fps %2.0f %.1f %.1f %d cap %-4s: game %2.0f/%2.0f/%2.0f, taken %2.0f/%2.0f/%2.0f, apart %3.0f/%2.0f/%2.0f ms, "
                                    "delay %3.0f/%3.0f/%3.0f ms, generated %3.0f/%3.0f/%3.0f, real only %.0f%%\n",
                                    fps, load.game, load.analysis, load.draw, first, uncapped ? "none" : "120", before.game, after.game, forced.game,
                                    before.taken, after.taken, forced.taken, before.spanMs, after.spanMs, forced.spanMs, before.delayMs,
                                    after.delayMs, forced.delayMs, before.generated, after.generated, forced.generated, 100 * after.real);
                        assert(after.game > before.game - 1 && after.delayMs < std::max(before.delayMs + 1, 75.0));
                        if (load.game <= 3) assert(after.game > 59.0 / 60 * fps && after.spanMs < 1.1e3 / std::min(fps, 30.0) && after.delayMs < 95);
                        if (load.game <= 8) assert(after.generated > (fps > 30 ? 55 : 80));
                        // Force: more frames where the GPU has room for them,
                        // never real frames only, less late than without KeepUp.
                        assert(forced.game > 0.8 * after.game && forced.real < 0.05 && forced.delayMs < std::max(before.delayMs + 1, 75.0));
                        if (uncapped && fps > 30 && load.game <= 3 && load.draw < 2) assert(forced.generated > 3 * after.generated);
                        // Room for extra frames: most of them stay.
                        if (uncapped && fps < 60 && load.game <= 3 && load.draw < 2) assert(after.generated > 0.95 * before.generated);
                    }
                }
            }
        }
    }
    // With costlier frames the gain of Force swings between 1.3 and 1.9 with
    // the game's exact rate: over several rates.
    for (const bool first : {false, true}) {
        double gain = 0;
        for (const double fps : {57.0, 58.0, 59.0, 60.0, 61.0, 62.0, 63.0}) {
            const Load load{3, 9.5, 3, first};
            const double more = keepUp(fps, load, true, true, true).generated / keepUp(fps, load, true, true, false).generated;
            assert(more > 1.2);
            gain += more / 7;
        }
        std::printf("3.0 ms a frame, engine first %d: Force generates %.2f times as many\n", first, gain);
        assert(gain > 1.4);
    }
    // A game whose frames finish long after their present: a frame that finds
    // the reader full is taken in, not replaced by the next one.
    for (const bool force : {false, true}) {
        const Kept kept = keepUp(29.4, {20.4, 5, 1.9, false, 35}, false, true, force, {0.9});
        std::printf("frames done late, Force %d: game %.1f, taken %.1f, apart %.0f ms, delay %.0f ms\n", force, kept.game, kept.taken, kept.spanMs, kept.delayMs);
        assert(kept.taken > 0.97 * kept.game && kept.delayMs < 130);
    }
    // x2 without a cap at half the display's rate has no extra frames to draw:
    // it takes in every game frame, also with Force.
    for (const double fps : {54.0, 60.0, 64.0}) {
        const Kept kept = keepUp(fps, {6, 5, 1.9, false}, true, true, true, {0.3, 30, 10, -1, 0, 2});
        std::printf("x2, no cap, %.0f fps: taken %.1f, apart %.0f ms, delay %.0f ms, generated %.0f\n", kept.game, kept.taken, kept.spanMs, kept.delayMs, kept.generated);
        assert(kept.taken > 0.95 * kept.game);
        // More work than the GPU has time for: about every second one again.
        const Kept full = keepUp(fps, {8, 9.5, 1.9, false}, true, true, true, {0.3, 30, 10, -1, 0, 2});
        assert(full.game > 0.95 * fps && full.taken > 0.38 * fps && full.taken < 0.75 * fps && full.delayMs < 80);
    }
    // Five minutes of an uneven game: the level settles.
    std::puts("five minutes, no cap: level changes a minute after the first one");
    for (const bool force : {false, true}) for (const bool first : {false, true}) {
        for (const double fps : {60.0, 30.0}) {
            for (const double jitter : {0.1, 0.5}) {
                for (const Load& cost : {Load{3, 9.5, 1.8, false}, Load{3, 9.5, 3, false}, Load{8, 9.5, 3, false}, Load{13, 9.5, 3, false}}) {
                    const Kept kept = keepUp(fps, {cost.game, cost.analysis, cost.draw, first}, true, true, force, {jitter, 300});
                    std::printf("%s %2.0f fps %2.0f %.1f %d jitter %.1f: %.1f, taken %2.0f, apart %2.0f ms, delay %3.0f ms, generated %3.0f, real only %.0f%%\n",
                                force ? "force" : "     ", fps, cost.game, cost.draw, first, jitter, kept.changes, kept.taken, kept.spanMs, kept.delayMs,
                                kept.generated, 100 * kept.real);
                    assert(kept.changes <= 4);
                }
            }
        }
    }
    // A game faster than the display fills the GPU, and an in-between frame then
    // takes longer than a refresh: real frames, also with Force.
    for (const double fps : {1800.0, 450.0, 240.0, 180.0, 144.0}) {
        for (const double draw : {1.8, 7.0, 10.0}) {
            for (const bool force : {false, true}) {
                const Load load{std::min(3.0, 1000 / fps), fps > 250 ? 0.0 : 9.5, draw, false};
                const Kept kept = keepUp(fps, load, true, true, force, {0.1, 10, 5});
                std::printf("%4.0f fps game, %4.1f ms a frame, Force %d: game %4.0f, taken %4.0f, largest step %3.0f ms, delay %3.0f ms, generated %3.0f, real only %3.0f%%\n",
                            fps, draw, force, kept.game, kept.taken, kept.jumpMs, kept.delayMs, kept.generated, 100 * kept.real);
                assert(kept.real > 0.9 && kept.jumpMs < 25 && kept.delayMs < 50);
                assert(fps < 200 || kept.taken < 125);  // the display's rate, the rest of the GPU is the game's
            }
        }
    }
    // Force switched on after two minutes works at once, and hitches every
    // 20 s do not take the level down for good.
    {
        const Load light{3, 9.5, 1.8, false};
        const Kept fresh = keepUp(60, light, true, true, true, {0.1, 8, 5});
        const Kept switched = keepUp(60, light, true, true, false, {0.1, 128, 5, 120});
        std::printf("Force from the start %.0f generated/s, switched on after two minutes %.0f\n", fresh.last, switched.last);
        for (const double hitchMs : {120.0, 200.0}) {
            for (const bool first : {false, true}) {
                for (const bool force : {false, true}) {
                    const Load load{3, 9.5, 1.8, first};
                    const Kept even = keepUp(60, load, true, true, force, {0.1, 300, 60});
                    const Kept kept = keepUp(60, load, true, true, force, {0.1, 300, 60, -1, hitchMs});
                    std::printf("hitches of %.0f ms, engine first %d, Force %d: last minute %.0f generated/s, %.0f without, %.1f changes a minute\n",
                                hitchMs, first, force, kept.last, even.last, kept.changes);
                    assert(kept.last > 0.85 * even.last);
                }
            }
        }
        assert(switched.last > 0.9 * fresh.last);
    }
    // The CPU keeps the search while few pairs come late, whatever a hitch does.
    // Where many do the GPU has it for a while, longer each time.
    {
        CpuSearch search;
        for (int i = 0; i < 5000; ++i) {
            assert(search.use());
            search.pair(true, i % 10 != 0 && i % 1000 > 5);
        }
        for (int i = 0; i < 5000; ++i) {  // runs of fifteen
            assert(search.use());
            search.pair(true, i % 150 > 14);
        }
        const auto untilRest = [&] {
            int pairs = 0;
            for (; search.use(); ++pairs) search.pair(true, false);
            return pairs;
        };
        const auto restOf = [&] {
            int pairs = 0;
            for (; !search.use(); ++pairs) search.pair(false, true);
            return pairs;
        };
        for (int rest = CpuSearch::kRest; rest <= CpuSearch::kMaxRest; rest *= 2) {
            const int late = untilRest();
            assert(late > 20 && late < 60);
            assert(restOf() == rest);
        }
        untilRest();
        assert(restOf() == CpuSearch::kMaxRest);
        for (int i = 0; i < CpuSearch::kCalm; ++i) search.pair(true, true);
        untilRest();
        assert(restOf() == CpuSearch::kRest);
    }
    return 0;
}
