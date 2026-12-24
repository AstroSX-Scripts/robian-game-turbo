#pragma once
#include <cstdarg>
#include <cstdio>
#include <string>
enum { ANDROID_LOG_DEBUG = 3, ANDROID_LOG_INFO = 4, ANDROID_LOG_WARN = 5, ANDROID_LOG_ERROR = 6 };
// The engine's log lines, kept so a test can check what was said.
inline std::string& stubLog() { static std::string log; return log; }
inline int __android_log_print(int, const char* tag, const char* fmt, ...) {
    char line[1024];
    va_list a; va_start(a, fmt); vsnprintf(line, sizeof(line), fmt, a); va_end(a);
    stubLog() += std::string("[") + tag + "] " + line + "\n";
    return 0;
}
