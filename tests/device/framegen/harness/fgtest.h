#pragma once
// A small test runner for the frame generation device tests: tests register
// themselves with FG_TEST, run in a fixed group order and report each check
// that fails with its file and line. A test fails loudly and keeps going
// after FG_CHECK; FG_REQUIRE ends it at once. Numbers a test measures are
// recorded with metric() so a later run can compare against them (--save,
// --baseline).
#include <cstdarg>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace fgtest {

class Env;

struct Options {
    std::vector<std::string> only;   // run tests whose full name contains one of these
    std::vector<std::string> skip;   // and none of these
    std::vector<std::string> groups; // only these groups
    bool list = false;
    int perfWidth = 0, perfHeight = 0;  // size of the timing runs
    int qualityWidth = 960, qualityHeight = 544;
    int frames = 120;                   // real frames per timing run
    int longFrames = 1800;              // real frames of the long run
    double maxDropPercent = 2.0;        // allowed share of real frames over budget
    int failHz = 120;                   // display rate whose budget fails a timing test
    bool perfFail = true;               // false: timing budgets only report
    std::string save, baseline;         // metric files
    double tolerance = 10.0;            // % slower than the baseline that fails
    std::string source;                 // "ahb" or "gltex" frame sources ("" = default)
    std::string search;                 // who searches for motion, "cpu" or "gpu" ("" = as in a game)
};

struct Metric {
    double value;
    std::string unit;
    bool lowerIsBetter;
};

class Context {
public:
    Context(const Options& options, Env& env) : options(options), env_(env) {}
    const Options& options;

    // The EGL/GLES 3.1 context the GPU tests share; skips the test when the
    // driver tests could not set one up.
    Env& gl();
    Env& env() { return env_; }

    void info(const char* format, ...) __attribute__((format(printf, 2, 3)));
    void warn(const char* format, ...) __attribute__((format(printf, 2, 3)));
    void fail(const char* file, int line, const char* format, ...) __attribute__((format(printf, 4, 5)));
    [[noreturn]] void skip(const char* format, ...) __attribute__((format(printf, 2, 3)));
    [[noreturn]] void stop();  // ends the test after a failed FG_REQUIRE

    // Recorded under "<test>.<key>" for --save and --baseline.
    void metric(const std::string& key, double value, const char* unit, bool lowerIsBetter);
    const std::map<std::string, Metric>& metrics() const { return metrics_; }

    // Shared between tests of one run (for example the measured pass costs
    // the pacing replay reuses).
    std::map<std::string, std::vector<double>> shared;

    // Runner side.
    void begin(const std::string& name);
    int failures() const { return failures_; }
    bool hasWarnings() const { return warnings_ > 0; }

private:
    Env& env_;
    std::string test_;
    int failures_ = 0, warnings_ = 0;
    std::map<std::string, Metric> metrics_;
};

struct Skip {
    std::string reason;
};
struct Stop {};

using TestFunction = std::function<void(Context&)>;
struct Registrar {
    Registrar(const char* group, const char* name, const char* summary, TestFunction function);
};
// For tests made from a table (one test per scene): call from a static
// initializer.
void add(const std::string& group, const std::string& name, const std::string& summary, TestFunction function);

int run(int argc, char** argv);

}  // namespace fgtest

#define FG_TEST_JOIN2(a, b) a##b
#define FG_TEST_JOIN(a, b) FG_TEST_JOIN2(a, b)
// FG_TEST(group, name, "what it checks") { ... uses ctx ... }
#define FG_TEST(group, name, summary)                                                              \
    static void FG_TEST_JOIN(fgtest_, FG_TEST_JOIN(group, FG_TEST_JOIN(_, name)))(fgtest::Context&); \
    static const fgtest::Registrar FG_TEST_JOIN(fgtest_registrar_, FG_TEST_JOIN(group, FG_TEST_JOIN(_, name)))( \
        #group, #name, summary, FG_TEST_JOIN(fgtest_, FG_TEST_JOIN(group, FG_TEST_JOIN(_, name))));  \
    static void FG_TEST_JOIN(fgtest_, FG_TEST_JOIN(group, FG_TEST_JOIN(_, name)))(fgtest::Context & ctx)

// Records a failure and goes on with the test.
#define FG_CHECK(condition, ...)                                                    \
    do {                                                                            \
        if (!(condition)) ctx.fail(__FILE__, __LINE__, __VA_ARGS__);                \
    } while (0)
// Records a failure and ends the test.
#define FG_REQUIRE(condition, ...)                                                  \
    do {                                                                            \
        if (!(condition)) {                                                         \
            ctx.fail(__FILE__, __LINE__, __VA_ARGS__);                              \
            ctx.stop();                                                             \
        }                                                                           \
    } while (0)
