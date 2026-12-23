// Checks what FrameGenV2 learns about a game's camera from the touches (Follow.h).
//   g++ -std=c++17 -O2 -Wall -Wextra -I ../../../../../../shared/native/engine framegen_v2_follow_test.cpp -o /tmp/follow && /tmp/follow
#include "FrameGenV2/Follow.h"
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <random>
#include <vector>

using fgv2::Follower;
using fgv2::Look;
using fgv2::Touch;
using fgv2::Touches;

namespace {
int failures = 0;
void expect(bool ok, const char* what) {
    if (ok) return;
    ++failures;
    std::printf("  FAILED: %s\n", what);
}

struct Game {
    double fps = 10, lag = 1.0;            // lag: periods from reading the touches to presenting
    double gainX = 2.5, gainY = 2.5;       // half widths of picture per width of finger
    double smooth = 0.0;                   // seconds the camera takes to follow
    double noise = 0.003, jitter = 0.0, late = 0.008;
    bool left = false;
    std::function<bool(double)> menu = [](double) { return false; };
    std::function<Look(double)> finger;    // position over time, widths
    std::function<bool(double)> down = [](double t) { return std::fmod(t, 0.8) < 0.6; };
};
struct Result {
    double off = 0, without = 0;  // mean angle between the picture shown and the finger's camera
    double follow = 0;            // share of the refreshes that were moved
    double jump = 0;              // largest change of the shown camera in a refresh beyond the finger's
    Follower::State state = Follower::State::Untouched;
    double lag = 0, fit = 0;
};

Look swipes(double t) {  // each swipe speeds up and slows down
    const int n = int(t / 0.8);
    const double u = std::min(std::fmod(t, 0.8) / 0.6, 1.0), s = u * u * (3 - 2 * u);
    const double angle = n * 2.4;
    return {0.75 + 0.18 * s * std::cos(angle), 0.25 + 0.1 * s * std::sin(angle)};
}

Result play(const Game& game, double seconds = 10.0) {
    std::mt19937 random(1);
    std::normal_distribution<double> gauss(0.0, 1.0);
    Touches touches;
    Follower follower;
    Result result;
    const double step = 0.001, period = 1.0 / game.fps, refresh = 1.0 / 120.0;
    std::vector<Look> camera(size_t(seconds / step) + 2), wanted(camera.size());
    Look sum{}, at{}, eased{};
    bool touching = false;
    const auto ns = [](double t) { return int64_t((t + 100.0) * 1e9); };
    double nextFrame = period, nextTouch = 0, nextRefresh = 0, previous = 0, before = 0;
    int refreshes = 0, moved = 0, counted = 0;
    Look lastShown{}, lastCamera{};
    for (size_t i = 0; double(i) * step < seconds; ++i) {
        const double t = double(i) * step;
        const bool down = game.down(t);
        Look finger = game.finger ? game.finger(t) : swipes(t);
        if (game.left) finger.x -= 0.5;
        const bool menu = game.menu(t);
        if (down && touching && !menu && !game.left) {
            sum.x += game.gainX * (finger.x - at.x);
            sum.y += game.gainY * (finger.y - at.y);
        }
        at = finger;
        if (game.smooth > 0) {
            eased.x += (sum.x - eased.x) * step / game.smooth;
            eased.y += (sum.y - eased.y) * step / game.smooth;
        } else eased = sum;
        camera[i] = wanted[i] = eased;
        if (down != touching || (down && t >= nextTouch)) {
            const Touch action = down && !touching ? Touch::Down : down ? Touch::Move : Touch::Up;
            touches.on(action, 3, float(finger.x), float(finger.y), ns(t), ns(t + game.late));
            nextTouch = t + 1.0 / 240.0;
            touching = down;
        }
        const auto drawn = [&](double stamp) {
            const double read = stamp - game.lag * period;
            return camera[size_t(std::max(0.0, read) / step)];
        };
        if (t >= nextFrame) {
            const Look a = drawn(previous), b = drawn(t);
            fgv2::Turn::Seen seen;
            seen.valid = std::hypot(b.x - a.x, b.y - a.y) < 0.4;
            seen.x = b.x - a.x + game.noise * gauss(random);
            seen.y = b.y - a.y + game.noise * gauss(random);
            follower.learn(touches, ns(previous), ns(t), period * 1e9, seen);
            before = previous;
            previous = t;
            nextFrame = t + period * (1.0 + game.jitter * gauss(random));
        }
        if (t >= nextRefresh && before > 0) {
            nextRefresh += refresh;
            // In-between frames run one period behind the real one.
            const float phase = float(std::min(1.0, (t - previous) / period));
            const Look a = drawn(before), b = drawn(previous);
            const Look base = {a.x + (b.x - a.x) * phase, a.y + (b.y - a.y) * phase};
            Look shift{};
            if (follower.step(touches))
                shift = follower.angleTo(touches, follower.shownAt(touches, ns(before), ns(previous), phase), ns(t));
            const Look shown = {base.x + shift.x, base.y + shift.y};
            if (t > 4.0) {
                ++refreshes;
                moved += follower.strength() > 0.9f;
                if (down && !menu) {
                    ++counted;
                    result.off += std::hypot(wanted[i].x - shown.x, wanted[i].y - shown.y);
                    result.without += std::hypot(wanted[i].x - base.x, wanted[i].y - base.y);
                }
                result.jump = std::max(result.jump, std::hypot(shown.x - lastShown.x - (wanted[i].x - lastCamera.x),
                                                              shown.y - lastShown.y - (wanted[i].y - lastCamera.y)));
            }
            lastShown = shown;
            lastCamera = wanted[i];
        }
    }
    result.off /= std::max(1, counted);
    result.without /= std::max(1, counted);
    result.follow = double(moved) / std::max(1, refreshes);
    result.state = follower.state();
    result.lag = follower.lagPeriods();
    result.fit = follower.fitted();
    return result;
}

Result show(const char* name, const Game& game) {
    const Result r = play(game);
    std::printf("%-34s off the finger by %.3f (without %.3f), followed %3.0f%%, lag %.2f, fit %.2f, largest step %.3f\n",
                name, r.off, r.without, 100 * r.follow, r.lag, r.fit, r.jump);
    return r;
}

// Smooth random values over a sphere of directions.
double noise(double u, double v) {
    const auto at = [](int x, int y) {
        uint32_t h = uint32_t(x) * 374761393u + uint32_t(y) * 668265263u;
        h = (h ^ (h >> 13)) * 1274126177u;
        return double((h ^ (h >> 16)) & 1023u) / 1023.0;
    };
    const int x = int(std::floor(u)), y = int(std::floor(v));
    const double a = u - x, b = v - y, s = a * a * (3 - 2 * a), t = b * b * (3 - 2 * b);
    return (at(x, y) * (1 - s) + at(x + 1, y) * s) * (1 - t) + (at(x, y + 1) * (1 - s) + at(x + 1, y + 1) * s) * t;
}

// The world around the camera, seen through a lens of |focal|.
fgv2::Small picture(double yaw, double pitch, double focal, bool dark, bool buttons) {
    fgv2::Small s;
    s.width = 148;
    s.height = 67;
    s.pixels.resize(size_t(s.width * s.height));
    const double cy = std::cos(yaw), sy = std::sin(yaw), cp = std::cos(pitch), sp = std::sin(pitch);
    for (int j = 0; j < s.height; ++j)
        for (int i = 0; i < s.width; ++i) {
            const double x = (i + 0.5) / 74 - 1, y = (j + 0.5 - 33.5) / 74;
            const double ry = y * cp - focal * sp, rz = y * sp + focal * cp, dx = x * cy - rz * sy, dz = x * sy + rz * cy;
            const double u = std::atan2(dx, dz) * 9, v = ry / std::hypot(dx, dz) * 9;
            double value = 140 * noise(u * 0.6, v * 0.6) + 110 * noise(u * 2, v * 2);
            if (dark) value = value > 165 ? 220 : 4;  // thin lights on black
            if (buttons && ((i - 125) * (i - 125) + (j - 50) * (j - 50) < 60 || (i - 22) * (i - 22) + (j - 48) * (j - 48) < 90)) value = 200;
            s.pixels[size_t(j * s.width + i)] = uint8_t(std::clamp(value, 0.0, 255.0));
        }
    return s;
}

void turns() {
    for (const auto& [focal, tilted] : {std::pair{0.6, 0.0}, {1.0, 0.0}, {1.8, 0.0}, {1.0, 0.5}})
        for (int kind = 0; kind < 2; ++kind) {
            fgv2::Turn turn;
            double worst = 0, yaw = 0, pitch = 0;
            int lost = 0, slow = 0;
            const double steps[][2] = {{.05, .01}, {.1, -.02}, {.2, .03}, {.3, 0}, {-.25, .05}, {-.1, -.05}, {0, 0}, {.02, .06}, {-.3, -.04}, {.15, .02}, {.004, 0}, {-.2, .02}};
            for (int round = 0; round < 2; ++round)
                for (const auto& step : steps) {
                    const double x = step[0] / focal, y = step[1] / focal + (round == 0 && &step == steps ? tilted : 0.0);
                    const auto seen = turn.between(picture(yaw, pitch, focal, kind == 1, true), picture(yaw + x, pitch + y, focal, kind == 1, true));
                    yaw += x;
                    pitch += y;
                    lost += !seen.valid;
                    if (seen.valid && round == 1) worst = std::max(worst, std::hypot(seen.x - step[0], seen.y - step[1]));
                    ++slow;
                }
            std::printf("turns, lens %.1f, looking %2.0f up, %-15s worst error %.3f half widths, lost %d of %d, lens seen as %.1f, tilt %2.0f\n", focal, tilted * 57.3,
                        kind ? "lights on black" : "bright world", worst, lost, slow, turn.focal(), std::atan(turn.tilt()) * 57.3);
            expect(worst < 0.04 && lost <= 2 && std::fabs(std::log(turn.focal() / focal)) < 0.35, "the turn is found");
        }
    fgv2::Turn turn;
    fgv2::Small one = picture(0, 0, 1, false, false), other = picture(2.5, 0.8, 0.5, true, false), flat = one;
    std::fill(flat.pixels.begin(), flat.pixels.end(), uint8_t(80));
    expect(!turn.between(one, other).valid, "another scene is no turn");
    expect(!turn.between(flat, flat).valid, "an empty picture tells nothing");
}
}  // namespace

int main() {
    turns();
    for (double lag : {0.0, 1.0, 1.3, 2.0, 3.0})
        for (double fps : {10.0, 40.0}) {
            Game g;
            g.fps = fps;
            g.lag = lag;
            char name[64];
            std::snprintf(name, sizeof name, "%.0f fps, %.1f frames behind", fps, lag);
            const Result r = show(name, g);
            expect(r.off < 0.25 * r.without && r.follow > 0.8, "the picture is where the finger is");
        }
    Game inverted;
    inverted.gainY = -1.2;
    inverted.gainX = 4.0;
    Result r = show("inverted Y, other speed", inverted);
    expect(r.off < 0.25 * r.without, "each axis has its own speed and sign");
    Game smooth;
    smooth.smooth = 0.06;
    r = show("smoothed camera", smooth);
    expect(r.off < 0.5 * r.without, "a smoothed camera is still followed");
    Game uneven;
    uneven.jitter = 0.15;
    uneven.fps = 30;
    r = show("uneven frames", uneven);
    expect(r.off < 0.4 * r.without, "uneven frames are followed");
    Game steady;
    steady.finger = [](double t) { return Look{0.55 + 0.3 * std::fmod(t, 0.8) / 0.6, 0.3}; };
    r = show("constant speed", steady);
    expect(r.off < 0.35 * r.without, "constant speed is followed");
    Game left;
    left.left = true;
    r = show("left finger only", left);
    expect(r.follow == 0 && r.state == Follower::State::Untouched, "the movement stick is not followed");
    Game late;
    late.late = 0.09;
    r = show("touches read late", late);
    expect(r.follow == 0 && r.state == Follower::State::Late, "late touches are not followed");
    Game stick;
    stick.gainX = stick.gainY = 0;
    r = show("camera ignores the finger", stick);
    expect(r.follow == 0, "nothing is moved when the camera ignores the finger");
    Game menu;
    menu.menu = [](double t) { return t > 5.0 && t < 6.6; };
    r = show("a menu for two seconds", menu);
    expect(r.state == Follower::State::Following, "followed again after a menu");
    std::printf("%s\n", failures ? "FAILED" : "all passed");
    return failures ? 1 : 0;
}
