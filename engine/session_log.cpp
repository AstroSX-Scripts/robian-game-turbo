#include "session_log.h"
#include "hook.h"
#include "screen.h"

#include <android/log.h>
#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <dlfcn.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <algorithm>
#include <string>
#include <vector>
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
// Where the lines go: a file the host names and the game's own session log. The
// virtual environment keeps both.
struct Copy {
    std::atomic<int> fd{-1};
    std::atomic<off_t> written{0};
    bool wanted() const {
        return fd.load(std::memory_order_relaxed) >= 0 && written.load(std::memory_order_relaxed) < kLimit;
    }
};
Copy hostCopy, sessionCopy;
std::atomic<bool> hooked{false};
thread_local bool inside = false;

void (*originalWriteMessage)(void*) = nullptr;  // __android_log_write_log_message
int (*originalBufWrite)(int, int, const char*, const char*) = nullptr;

char priorityLetter(int priority) {
    switch (priority) {
        case ANDROID_LOG_VERBOSE:
            return 'V';
        case ANDROID_LOG_DEBUG:
            return 'D';
        case ANDROID_LOG_INFO:
            return 'I';
        case ANDROID_LOG_WARN:
            return 'W';
        case ANDROID_LOG_ERROR:
            return 'E';
        case ANDROID_LOG_FATAL:
            return 'F';
        default:
            return '?';
    }
}

// liblog's own filter: lines it would drop (verbose lines of system
// libraries, such as AudioTrack's thousands a second) are not copied either.
int (*isLoggable)(int, const char*, int) = nullptr;

void append(Copy& copy, const std::string& out) {
    if (!copy.wanted()) return;
    const int fd = copy.fd.load(std::memory_order_relaxed);
    const off_t total = copy.written.fetch_add(off_t(out.size()), std::memory_order_relaxed) + off_t(out.size());
    if (total <= kLimit) {
        ssize_t ignored = write(fd, out.data(), out.size());
        (void)ignored;
    } else {
        static const char note[] = "--- log copy stopped: 12 MB reached ---\n";
        ssize_t ignored = write(fd, note, sizeof(note) - 1);
        (void)ignored;
    }
}

void record(int priority, const char* tag, const char* message) {
    if (inside || !message || (!hostCopy.wanted() && !sessionCopy.wanted())) return;
    inside = true;
    if (!isLoggable || isLoggable(priority, tag ? tag : "", ANDROID_LOG_VERBOSE)) {
        timespec now{};
        clock_gettime(CLOCK_REALTIME, &now);
        // The local time of the current second, worked out once per second.
        thread_local time_t cachedSecond = -1;
        thread_local tm local{};
        if (now.tv_sec != cachedSecond) {
            cachedSecond = now.tv_sec;
            time_t seconds = now.tv_sec;
            localtime_r(&seconds, &local);
        }
        char prefix[160];
        int prefixLength =
            snprintf(prefix, sizeof(prefix), "%02d-%02d %02d:%02d:%02d.%03ld %5d %5d %c %s: ", local.tm_mon + 1,
                     local.tm_mday, local.tm_hour, local.tm_min, local.tm_sec, now.tv_nsec / 1000000, getpid(),
                     static_cast<int>(syscall(SYS_gettid)), priorityLetter(priority), tag ? tag : "");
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
        append(hostCopy, out);
        append(sessionCopy, out);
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

// Inside a hooked liblog call on this thread: an entry point that calls
// another (or one inlined in another) is recorded once, by the outermost.
thread_local int depth = 0;
struct Depth {
    Depth() { ++depth; }
    ~Depth() { --depth; }
};

int (*originalWrite)(int, const char*, const char*) = nullptr;
int (*originalVprint)(int, const char*, const char*, va_list) = nullptr;
int (*originalPrint)(int, const char*, const char*, ...) = nullptr;
int (*originalBufPrint)(int, int, const char*, const char*, ...) = nullptr;
int (*realBufWrite)(int, int, const char*, const char*) = nullptr;

void writeMessage(void* raw) {
    auto* message = static_cast<LogMessage*>(raw);
    if (!depth && message && message->struct_size >= sizeof(LogMessage))
        record(message->priority, message->tag, message->message);
    Depth inside;
    if (originalWriteMessage) originalWriteMessage(raw);
}

int bufWrite(int buffer, int priority, const char* tag, const char* text) {
    if (!depth) record(priority, tag, text);
    Depth inside;
    return originalBufWrite ? originalBufWrite(buffer, priority, tag, text) : 0;
}

int logWrite(int priority, const char* tag, const char* text) {
    if (!depth) record(priority, tag, text);
    Depth inside;
    return originalWrite ? originalWrite(priority, tag, text) : 0;
}

// The formatted entry points are passed on already formatted, as liblog does
// itself (1 KB, its own limit), since variable arguments cannot be forwarded.
constexpr size_t kFormatted = 1024;
int bufWriteFormatted(int buffer, int priority, const char* tag, const char* text) {
    if (originalBufWrite) return originalBufWrite(buffer, priority, tag, text);
    return realBufWrite ? realBufWrite(buffer, priority, tag, text) : 0;
}

int logVprint(int priority, const char* tag, const char* format, va_list arguments) {
    if (depth) return originalVprint ? originalVprint(priority, tag, format, arguments) : 0;
    char text[kFormatted];
    vsnprintf(text, sizeof(text), format ? format : "", arguments);
    record(priority, tag, text);
    Depth inside;
    return bufWriteFormatted(0 /* LOG_ID_MAIN */, priority, tag, text);
}

int logPrint(int priority, const char* tag, const char* format, ...) {
    char text[kFormatted];
    va_list arguments;
    va_start(arguments, format);
    vsnprintf(text, sizeof(text), format ? format : "", arguments);
    va_end(arguments);
    if (!depth) record(priority, tag, text);
    Depth inside;
    return bufWriteFormatted(0 /* LOG_ID_MAIN */, priority, tag, text);
}

int logBufPrint(int buffer, int priority, const char* tag, const char* format, ...) {
    char text[kFormatted];
    va_list arguments;
    va_start(arguments, format);
    vsnprintf(text, sizeof(text), format ? format : "", arguments);
    va_end(arguments);
    if (!depth) record(priority, tag, text);
    Depth inside;
    return bufWriteFormatted(buffer, priority, tag, text);
}

template <class Function>
bool hook(void* library, const char* name, Function replacement, Function& original) {
    void* symbol = dlsym(library, name);
    if (!symbol) return false;
    void* backup = nullptr;
    if (robian::engine::hookFunction(symbol, reinterpret_cast<void*>(replacement), &backup, "session_log")) {
        original = nullptr;
        return false;
    }
    original = reinterpret_cast<Function>(backup);
    return true;
}

void startCopy(Copy& copy, const char* path) {
    if (!path || !*path) return;
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_APPEND | O_CLOEXEC, 0600);
    if (fd < 0) return;
    copy.written.store(0);
    int old = copy.fd.exchange(fd);
    if (old >= 0) close(old);
    if (hooked.exchange(true)) return;
    initializeVirtualShortHooks();
    void* liblog = dlopen("liblog.so", RTLD_NOW | RTLD_NOLOAD);
    if (!liblog) liblog = dlopen("liblog.so", RTLD_NOW);
    if (!liblog) return;
    // Each entry point is hooked: liblog may inline one into another (Java Log
    // and __android_log_print never reach __android_log_write_log_message on
    // some builds), and the recursion guard records a line only once.
    isLoggable = reinterpret_cast<int (*)(int, const char*, int)>(dlsym(liblog, "__android_log_is_loggable"));
    realBufWrite =
        reinterpret_cast<int (*)(int, int, const char*, const char*)>(dlsym(liblog, "__android_log_buf_write"));
    int hooks = 0;
    hooks += hook(liblog, "__android_log_write_log_message", writeMessage, originalWriteMessage);
    hooks += hook(liblog, "__android_log_buf_write", bufWrite, originalBufWrite);
    hooks += hook(liblog, "__android_log_write", logWrite, originalWrite);
    if (realBufWrite) {
        hooks += hook(liblog, "__android_log_vprint", logVprint, originalVprint);
        hooks += hook(liblog, "__android_log_print", logPrint, originalPrint);
        hooks += hook(liblog, "__android_log_buf_print", logBufPrint, originalBufPrint);
    }
    const int result = hooks ? 0 : -1;
    __android_log_print(result ? ANDROID_LOG_WARN : ANDROID_LOG_INFO, "VirtualDiag", "Process log copy %s: %s",
                        result ? "unavailable" : "on", path);
}
}  // namespace

namespace robian::engine {
void copyLogTo(const char* path) { startCopy(hostCopy, path); }

void startSessionLog(const std::string& folder) {
    constexpr size_t kKeep = 10;
    for (size_t slash = folder.find('/', 1);; slash = folder.find('/', slash + 1)) {
        mkdir(folder.substr(0, slash).c_str(), 0700);
        if (slash == std::string::npos) break;
    }
    std::vector<std::string> logs;
    if (DIR* directory = opendir(folder.c_str())) {
        while (dirent* entry = readdir(directory)) {
            const std::string name = entry->d_name;
            if (name.size() > 4 && name.compare(name.size() - 4, 4, ".log") == 0) logs.push_back(name);
        }
        closedir(directory);
    }
    // Names are start times in milliseconds, all of one length: the oldest sort first.
    std::sort(logs.begin(), logs.end());
    for (size_t i = 0; logs.size() - i >= kKeep && i < logs.size(); ++i) unlink((folder + "/" + logs[i]).c_str());
    timespec now{};
    clock_gettime(CLOCK_REALTIME, &now);
    const long long started = (long long)now.tv_sec * 1000 + now.tv_nsec / 1000000;
    startCopy(sessionCopy, (folder + "/" + std::to_string(started) + ".log").c_str());
}
}  // namespace robian::engine
