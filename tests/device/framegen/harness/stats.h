#pragma once
// Summary of a series of times (ms): mean, percentiles, worst, and how many
// went over a budget.
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

namespace fgtest {

struct Stats {
    size_t count = 0;
    double mean = 0, p50 = 0, p90 = 0, p99 = 0, worst = 0, best = 0, stddev = 0;

    static Stats of(std::vector<double> values) {
        Stats s;
        values.erase(std::remove_if(values.begin(), values.end(), [](double v) { return !std::isfinite(v) || v < 0; }),
                     values.end());
        s.count = values.size();
        if (values.empty()) return s;
        std::sort(values.begin(), values.end());
        double sum = 0;
        for (double v : values) sum += v;
        s.mean = sum / double(values.size());
        double squares = 0;
        for (double v : values) squares += (v - s.mean) * (v - s.mean);
        s.stddev = std::sqrt(squares / double(values.size()));
        auto at = [&](double q) {  // nearest rank
            const size_t rank = size_t(std::ceil(q * double(values.size())));
            return values[std::min(values.size() - 1, rank > 0 ? rank - 1 : 0)];
        };
        s.p50 = at(0.50);
        s.p90 = at(0.90);
        s.p99 = at(0.99);
        s.best = values.front();
        s.worst = values.back();
        return s;
    }

    static size_t over(const std::vector<double>& values, double budget) {
        return size_t(std::count_if(values.begin(), values.end(), [&](double v) { return v > budget; }));
    }
};

}  // namespace fgtest
