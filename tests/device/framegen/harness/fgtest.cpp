#include "fgtest.h"
#include "engine_stubs.h"
#include "env.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>

namespace fgtest {
namespace {

struct Entry {
    std::string group, name, summary;
    TestFunction function;
    int order;
};

std::vector<Entry>& registry() {
    static std::vector<Entry> entries;
    return entries;
}

// Groups run in this order: the driver first, so every later test can rely
// on a working context or skip with the driver's reason.
int groupRank(const std::string& group) {
    static const char* order[] = {"driver",  "quality", "scene",     "upscale", "perf",  "contention",
                                  "latency", "pacing",  "stability", "thermal", "report"};
    for (int i = 0; i < int(sizeof(order) / sizeof(order[0])); ++i)
        if (group == order[i]) return i;
    return 100;
}

std::vector<std::string> split(const std::string& list) {
    std::vector<std::string> parts;
    std::stringstream stream(list);
    std::string part;
    while (std::getline(stream, part, ','))
        if (!part.empty()) parts.push_back(part);
    return parts;
}

std::string vformat(const char* format, va_list args) {
    va_list copy;
    va_copy(copy, args);
    const int size = std::vsnprintf(nullptr, 0, format, copy);
    va_end(copy);
    std::string text(size > 0 ? size_t(size) : 0, '\0');
    if (size > 0) std::vsnprintf(&text[0], size_t(size) + 1, format, args);
    return text;
}

void usage() {
    std::printf(
        "Frame generation tests that run on the phone (see tests/device/README.md).\n"
        "  --list                 list the tests and exit\n"
        "  --only=a,b             run tests whose name contains a or b (e.g. --only=quality.turn)\n"
        "  --skip=a,b             leave out tests whose name contains a or b\n"
        "  --group=g,h            run only these groups: driver quality scene upscale perf contention latency pacing stability thermal report\n"
        "  --size=WxH             size of the timing runs (default 1920x864 on the phone)\n"
        "  --quality-size=WxH     size of the quality scenes (default 960x544)\n"
        "  --frames=N             real frames per timing run (default 120)\n"
        "  --long=N               real frames of the long run (default 1800)\n"
        "  --fail-hz=R            display rate whose frame budget fails a timing test (60, 90, 120)\n"
        "  --max-drops=P          %% of real frames allowed over that budget (default 2)\n"
        "  --no-perf-fail         timing budgets only report, never fail\n"
        "  --save=FILE            write every measured number to FILE\n"
        "  --baseline=FILE        fail when a number is worse than in FILE (saved earlier with --save)\n"
        "  --tolerance=P          %% slower than the baseline that fails (default 10)\n"
        "  --source=ahb|gltex     how test frames reach the engine (default ahb on the phone)\n"
        "  --search=cpu|gpu       who searches for motion (default as in a game: the CPU where it can)\n"
        "Environment: FGTEST_VERBOSE=1 shows the engine's info log; FGTEST_EGL_LIB and\n"
        "FGTEST_GLES_LIB choose the driver files.\n");
}

bool parseSize(const char* text, int& width, int& height) {
    return std::sscanf(text, "%dx%d", &width, &height) == 2 && width >= 64 && height >= 64;
}

bool parse(int argc, char** argv, Options& options) {
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        auto value = [&](const char* name) -> const char* {
            const size_t length = std::strlen(name);
            if (arg.compare(0, length, name) == 0 && arg.size() > length && arg[length] == '=')
                return argv[i] + length + 1;
            return nullptr;
        };
        if (arg == "--help" || arg == "-h") {
            usage();
            std::exit(0);
        } else if (arg == "--list") {
            options.list = true;
        } else if (arg == "--no-perf-fail") {
            options.perfFail = false;
        } else if (const char* v = value("--only")) {
            options.only = split(v);
        } else if (const char* v = value("--skip")) {
            options.skip = split(v);
        } else if (const char* v = value("--group")) {
            options.groups = split(v);
        } else if (const char* v = value("--size")) {
            if (!parseSize(v, options.perfWidth, options.perfHeight)) return false;
        } else if (const char* v = value("--quality-size")) {
            if (!parseSize(v, options.qualityWidth, options.qualityHeight)) return false;
        } else if (const char* v = value("--frames")) {
            options.frames = std::max(10, std::atoi(v));
        } else if (const char* v = value("--long")) {
            options.longFrames = std::max(60, std::atoi(v));
        } else if (const char* v = value("--fail-hz")) {
            options.failHz = std::atoi(v);
            if (options.failHz != 60 && options.failHz != 90 && options.failHz != 120) return false;
        } else if (const char* v = value("--max-drops")) {
            options.maxDropPercent = std::atof(v);
        } else if (const char* v = value("--save")) {
            options.save = v;
        } else if (const char* v = value("--baseline")) {
            options.baseline = v;
        } else if (const char* v = value("--tolerance")) {
            options.tolerance = std::atof(v);
        } else if (const char* v = value("--source")) {
            options.source = v;
            if (options.source != "ahb" && options.source != "gltex") return false;
        } else if (const char* v = value("--search")) {
            options.search = v;
            if (options.search != "cpu" && options.search != "gpu") return false;
        } else {
            std::fprintf(stderr, "unknown option %s\n", arg.c_str());
            return false;
        }
    }
    if (options.perfWidth == 0) {
#ifdef __ANDROID__
        options.perfWidth = 1920;  // a 2400x1080 phone's game surface at 0.8 scale
        options.perfHeight = 864;
#else
        options.perfWidth = 960;  // the software GPU is slow
        options.perfHeight = 544;
#endif
    }
#ifndef __ANDROID__
    if (options.source == "ahb") {
        std::fprintf(stderr, "--source=ahb needs Android (AHardwareBuffer)\n");
        return false;
    }
#endif
    return true;
}

bool selected(const Options& options, const Entry& entry) {
    const std::string full = entry.group + "." + entry.name;
    if (!options.groups.empty() &&
        std::find(options.groups.begin(), options.groups.end(), entry.group) == options.groups.end())
        return false;
    if (!options.only.empty() && std::none_of(options.only.begin(), options.only.end(),
                                              [&](const std::string& s) { return full.find(s) != std::string::npos; }))
        return false;
    return std::none_of(options.skip.begin(), options.skip.end(),
                        [&](const std::string& s) { return full.find(s) != std::string::npos; });
}

}  // namespace

Registrar::Registrar(const char* group, const char* name, const char* summary, TestFunction function) {
    add(group, name, summary, std::move(function));
}

void add(const std::string& group, const std::string& name, const std::string& summary, TestFunction function) {
    registry().push_back({group, name, summary, std::move(function), int(registry().size())});
}

Env& Context::gl() {
    std::string error;
    if (!env_.setup(error)) {
        // The whole reason is printed once by driver.egl_loads.
        skip("no GLES 3.1 context (why: driver.egl_loads)");
    }
    return env_;
}

void Context::info(const char* format, ...) {
    va_list args;
    va_start(args, format);
    const std::string text = vformat(format, args);
    va_end(args);
    std::printf("         %s\n", text.c_str());
    std::fflush(stdout);
}

void Context::warn(const char* format, ...) {
    va_list args;
    va_start(args, format);
    const std::string text = vformat(format, args);
    va_end(args);
    std::printf("  WARN   %s\n", text.c_str());
    std::fflush(stdout);
    ++warnings_;
}

void Context::fail(const char* file, int line, const char* format, ...) {
    va_list args;
    va_start(args, format);
    const std::string text = vformat(format, args);
    va_end(args);
    const char* base = std::strrchr(file, '/');
    std::printf("  FAIL   %s:%d: %s\n", base ? base + 1 : file, line, text.c_str());
    std::fflush(stdout);
    ++failures_;
}

void Context::skip(const char* format, ...) {
    va_list args;
    va_start(args, format);
    const std::string text = vformat(format, args);
    va_end(args);
    throw Skip{text};
}

void Context::stop() { throw Stop{}; }

void Context::metric(const std::string& key, double value, const char* unit, bool lowerIsBetter) {
    if (!std::isfinite(value)) return;
    metrics_[test_ + "." + key] = {value, unit, lowerIsBetter};
}

void Context::begin(const std::string& name) {
    test_ = name;
    failures_ = 0;
    warnings_ = 0;
}

int run(int argc, char** argv) {
    Options options;
    if (!parse(argc, argv, options)) {
        usage();
        return 2;
    }
    std::vector<Entry> entries = registry();
    std::stable_sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) {
        const int ra = groupRank(a.group), rb = groupRank(b.group);
        return ra != rb ? ra < rb : a.order < b.order;
    });
    if (options.list) {
        for (const Entry& entry : entries)
            std::printf("%-34s %s\n", (entry.group + "." + entry.name).c_str(), entry.summary.c_str());
        return 0;
    }
#ifdef __ANDROID__
    std::printf("Frame generation device tests (Android, %zu-bit)\n", sizeof(void*) * 8);
#else
    std::printf("Frame generation device tests (host build: software GPU, timings are not phone timings)\n");
#endif
    if (!options.search.empty()) searchOnCpu(options.search == "cpu");
    Env env;
    Context ctx(options, env);
    int passed = 0, skipped = 0, total = 0;
    std::vector<std::string> failed;
    const auto started = std::chrono::steady_clock::now();
    for (const Entry& entry : entries) {
        if (!selected(options, entry)) continue;
        const std::string full = entry.group + "." + entry.name;
        ++total;
        std::printf("[ RUN  ] %s  (%s)\n", full.c_str(), entry.summary.c_str());
        std::fflush(stdout);
        ctx.begin(full);
        const auto t0 = std::chrono::steady_clock::now();
        std::string skipReason;
        bool crashed = false;
        try {
            entry.function(ctx);
        } catch (const Skip& s) {
            skipReason = s.reason;
        } catch (const Stop&) {
        } catch (const std::exception& e) {
            ctx.fail(__FILE__, __LINE__, "exception: %s", e.what());
            crashed = true;
        }
        if (env.ready()) {
            const int errors = env.glErrors();
            if (errors && !crashed) ctx.fail(__FILE__, __LINE__, "%d GL error(s) left pending by the test", errors);
        }
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        if (ctx.failures() > 0) {
            std::printf("[ FAIL ] %s (%.0f ms)\n", full.c_str(), ms);
            failed.push_back(full);
        } else if (!skipReason.empty()) {
            std::printf("[ SKIP ] %s: %s\n", full.c_str(), skipReason.c_str());
            ++skipped;
        } else {
            std::printf("[  OK  ] %s (%.0f ms)\n", full.c_str(), ms);
            ++passed;
        }
        std::fflush(stdout);
    }
    if (!options.save.empty()) {
        std::ofstream out(options.save);
        out << "# frame generation device test numbers: name value unit better\n";
        if (env.ready()) out << "# renderer " << env.renderer << "\n";
        for (const auto& [name, m] : ctx.metrics())
            out << name << ' ' << m.value << ' ' << m.unit << ' ' << (m.lowerIsBetter ? "lower" : "higher") << '\n';
        std::printf("Saved %zu numbers to %s\n", ctx.metrics().size(), options.save.c_str());
    }
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
    std::printf("\n%d tests: %d passed, %zu failed, %d skipped (%.1f s)\n", total, passed, failed.size(), skipped,
                seconds);
    for (const std::string& name : failed) std::printf("  FAILED %s\n", name.c_str());
    if (total == 0) {
        std::printf("No test matched the filters.\n");
        return 2;
    }
    return failed.empty() ? 0 : 1;
}

}  // namespace fgtest
