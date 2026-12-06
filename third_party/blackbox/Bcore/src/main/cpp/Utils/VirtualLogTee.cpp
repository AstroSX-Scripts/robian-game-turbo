#include "VirtualLogTee.h"
#include "VirtualScreen.h"
#include "Dobby/dobby.h"

#include <android/log.h>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <dlfcn.h>
#include <fcntl.h>
#include <string>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

// Copies every line the game process logs into a file of the session.
// Some systems (ColorOS LOG_FLOWCTRL) drop a process's lines past a quota
// before they reach logd, so a noisy game loses the very lines that say which
// renderer it chose or why something failed. Recording happens at the entry of
// liblog's write path, ahead of any such quota. Lines are only copied: what the
// game logs, and whether logd receives it, is unchanged.
namespace {
constexpr off_t kLimit = 12 * 1024 * 1024;
std::atomic<int> teeFd{-1};
std::atomic<off_t> written{0};
std::atomic<bool> hooked{false};
thread_local bool inside = false;

void (*originalWriteMessage)(void*) = nullptr;  // __android_log_write_log_message
int (*originalBufWrite)(int, int, const char*, const char*) = nullptr;

char priorityLetter(int priority) {
    switch (priority) {
        case ANDROID_LOG_VERBOSE: return 'V';
        case ANDROID_LOG_DEBUG: return 'D';
        case ANDROID_LOG_INFO: return 'I';
        case ANDROID_LOG_WARN: return 'W';
        case ANDROID_LOG_ERROR: return 'E';
        case ANDROID_LOG_FATAL: return 'F';
        default: return '?';
    }
}

void record(int priority, const char* tag, const char* message) {
    int fd = teeFd.load(std::memory_order_relaxed);
    if (fd < 0 || inside || !message) return;
    inside = true;
    if (written.load(std::memory_order_relaxed) < kLimit) {
        timespec now{};
        clock_gettime(CLOCK_REALTIME, &now);
        tm local{};
        time_t seconds = now.tv_sec;
        localtime_r(&seconds, &local);
        char prefix[160];
        int prefixLength = snprintf(prefix, sizeof(prefix), "%02d-%02d %02d:%02d:%02d.%03ld %5d %5d %c %s: ",
                                    local.tm_mon + 1, local.tm_mday, local.tm_hour, local.tm_min, local.tm_sec,
                                    now.tv_nsec / 1000000, getpid(), static_cast<int>(syscall(SYS_gettid)),
                                    priorityLetter(priority), tag ? tag : "");
        if (prefixLength < 0) prefixLength = 0;
        if (prefixLength >= static_cast<int>(sizeof(prefix))) prefixLength = sizeof(prefix) - 1;
        // One write per message keeps records from different threads whole (O_APPEND).
        std::string out;
        out.reserve(strlen(message) + prefixLength + 2);
        const char* line = message;
        while (true) {
            const char* end = strchr(line, '\n');
            size_t length = end ? size_t(end - line) : strlen(line);
            if (length || !end) {
                out.append(prefix, prefixLength);
                out.append(line, length);
                out.push_back('\n');
            }
            if (!end || !end[1]) break;
            line = end + 1;
        }
        off_t total = written.fetch_add(off_t(out.size()), std::memory_order_relaxed) + off_t(out.size());
        if (total <= kLimit) {
            ssize_t ignored = write(fd, out.data(), out.size());
            (void) ignored;
        } else {
            static const char note[] = "--- log copy stopped: 12 MB reached ---\n";
            ssize_t ignored = write(fd, note, sizeof(note) - 1);
            (void) ignored;
        }
    }
    inside = false;
}

// Mirrors struct __android_log_message (API 30), which older headers lack.
struct LogMessage {
    size_t struct_size;
    int32_t buffer_id;
    int32_t priority;
    const char* tag;
    const char* file;
    uint32_t line;
    const char* message;
};

void writeMessage(void* raw) {
    auto* message = static_cast<LogMessage*>(raw);
    if (message && message->struct_size >= sizeof(LogMessage)) record(message->priority, message->tag, message->message);
    if (originalWriteMessage) originalWriteMessage(raw);
}

int bufWrite(int buffer, int priority, const char* tag, const char* text) {
    record(priority, tag, text);
    return originalBufWrite ? originalBufWrite(buffer, priority, tag, text) : 0;
}
}

void installVirtualLogTee(const char* path) {
    if (!path || !*path) return;
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_APPEND | O_CLOEXEC, 0600);
    if (fd < 0) return;
    written.store(0);
    int old = teeFd.exchange(fd);
    if (old >= 0) close(old);
    if (hooked.exchange(true)) return;
    initializeVirtualShortHooks();
    void* liblog = dlopen("liblog.so", RTLD_NOW | RTLD_NOLOAD);
    if (!liblog) liblog = dlopen("liblog.so", RTLD_NOW);
    if (!liblog) return;
    int result = -1;
    // Every liblog entry point (Java Log, __android_log_print, _buf_write) ends in
    // __android_log_write_log_message from API 30; earlier versions in _buf_write.
    void* symbol = dlsym(liblog, "__android_log_write_log_message");
    if (symbol) {
        result = DobbyHook(symbol, reinterpret_cast<void*>(writeMessage), reinterpret_cast<void**>(&originalWriteMessage));
        if (result) originalWriteMessage = nullptr;
    }
    if (result) {
        symbol = dlsym(liblog, "__android_log_buf_write");
        if (symbol) {
            result = DobbyHook(symbol, reinterpret_cast<void*>(bufWrite), reinterpret_cast<void**>(&originalBufWrite));
            if (result) originalBufWrite = nullptr;
        }
    }
    __android_log_print(result ? ANDROID_LOG_WARN : ANDROID_LOG_INFO, "VirtualDiag",
                        "Process log copy %s: %s", result ? "unavailable" : "on", path);
}
