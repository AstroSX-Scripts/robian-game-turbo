#pragma once
// Stands in for <android/log.h> in the device tests: the engine's log lines
// go to stderr, next to the test output, instead of logcat. Warnings and
// errors always show; info and debug lines only with FGTEST_VERBOSE=1.
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
enum {
    ANDROID_LOG_UNKNOWN = 0,
    ANDROID_LOG_DEFAULT,
    ANDROID_LOG_VERBOSE,
    ANDROID_LOG_DEBUG,
    ANDROID_LOG_INFO,
    ANDROID_LOG_WARN,
    ANDROID_LOG_ERROR,
    ANDROID_LOG_FATAL,
    ANDROID_LOG_SILENT
};
inline int __android_log_print(int priority, const char* tag, const char* format, ...) {
    static const bool verbose = [] {
        const char* value = std::getenv("FGTEST_VERBOSE");
        return value && *value && *value != '0';
    }();
    if (priority < ANDROID_LOG_WARN && !verbose) return 0;
    va_list args;
    va_start(args, format);
    std::fprintf(stderr, "         [%s] ", tag);
    std::vfprintf(stderr, format, args);
    std::fprintf(stderr, "\n");
    va_end(args);
    return 0;
}
