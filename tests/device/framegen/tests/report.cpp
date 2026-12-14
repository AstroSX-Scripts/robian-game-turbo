// Compares this run's numbers with a saved run (--baseline FILE): an increase
// in ms or in drops, or a lower picture score, beyond the tolerance fails.
// Save a run with --save FILE on the same phone, then compare later builds.
#include "fgtest.h"
#include <cmath>
#include <fstream>
#include <sstream>

using namespace fgtest;

namespace {
// Differences smaller than these are noise whatever the percentage.
double minimumChange(const std::string& unit) {
    if (unit == "ms") return 0.2;
    if (unit == "dB") return 0.3;
    if (unit == "%") return 1.0;
    if (unit == "MiB") return 4.0;
    return 0.0;
}
}  // namespace

FG_TEST(report, baseline, "this run against a saved run of the same phone (--baseline FILE)") {
    if (ctx.options.baseline.empty()) ctx.skip("no --baseline FILE given (save one with --save FILE)");
    std::ifstream in(ctx.options.baseline);
    FG_REQUIRE(in, "cannot read %s", ctx.options.baseline.c_str());
    int compared = 0, worse = 0, better = 0;
    std::string line;
    while (std::getline(in, line)) {
        if (line.empty() || line[0] == '#') continue;
        std::istringstream fields(line);
        std::string name, unit, direction;
        double before = 0;
        if (!(fields >> name >> before >> unit >> direction)) continue;
        const auto it = ctx.metrics().find(name);
        if (it == ctx.metrics().end()) continue;  // not run this time
        const double now = it->second.value;
        const bool lower = direction == "lower";
        const double change = lower ? now - before : before - now;  // > 0: worse
        const double minimum = minimumChange(unit);
        ++compared;
        if (unit == "dB") {
            if (change > minimum) {
                ++worse;
                FG_CHECK(false, "%s: %.2f dB, was %.2f dB", name.c_str(), now, before);
            }
            continue;
        }
        const double percent = before != 0 ? 100.0 * change / std::fabs(before) : (change > 0 ? 100.0 : 0.0);
        if (change > minimum && percent > ctx.options.tolerance) {
            ++worse;
            FG_CHECK(false, "%s: %.3f %s, was %.3f (%+.1f%%, allowed %.0f%%)", name.c_str(), now, unit.c_str(),
                     before, lower ? percent : -percent, ctx.options.tolerance);
        } else if (-change > minimum && -percent > ctx.options.tolerance) {
            ++better;
            ctx.info("%s: %.3f %s, was %.3f (better)", name.c_str(), now, unit.c_str(), before);
        }
    }
    ctx.info("%d numbers compared: %d worse, %d better", compared, worse, better);
    FG_CHECK(compared > 0, "no number of this run is in %s (another phone, or other tests?)",
             ctx.options.baseline.c_str());
}
