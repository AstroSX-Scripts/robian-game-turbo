// /proc/cpuinfo as the profile's CPU: the app's cpuinfo_<package> file,
// served from memory to libc's open calls.
#include "device.h"
#include "../hook.h"
#include <android/log.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <linux/memfd.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <atomic>
#include <cerrno>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <set>
#include <utility>
#include <vector>

namespace robian::device {
namespace {
constexpr const char* kTag = "VirtualDevice";
using Open = int (*)(const char*, int, ...);
using OpenAt = int (*)(int, const char*, int, ...);
using Open2 = int (*)(const char*, int);
using OpenAt2 = int (*)(int, const char*, int);
std::atomic<Open> originalOpen{nullptr};
std::atomic<OpenAt> originalOpenAt{nullptr};
std::atomic<Open2> originalOpen2{nullptr};
std::atomic<OpenAt2> originalOpenAt2{nullptr};
std::atomic<decltype(&fopen)> originalFopen{nullptr};
std::string snapshot;
std::atomic<bool> logged{false}, failureLogged{false};
thread_local bool inHook = false;

bool matches(int directory, const char* path) {
    if (!path) return false;
    if (!std::strcmp(path, "/proc/cpuinfo")) return true;
    if (std::strcmp(path, "cpuinfo")) return false;
    char resolved[256];
    if (directory == AT_FDCWD) return getcwd(resolved, sizeof(resolved)) && !std::strcmp(resolved, "/proc");
    char link[64];
    std::snprintf(link, sizeof(link), "/proc/self/fd/%d", directory);
    ssize_t length = readlink(link, resolved, sizeof(resolved) - 1);
    if (length < 0) return false;
    resolved[length] = 0;
    return !std::strcmp(resolved, "/proc");
}
int openSnapshot(int flags) {
    int file = int(syscall(SYS_memfd_create, "cpuinfo", MFD_CLOEXEC | MFD_ALLOW_SEALING));
    if (file < 0) return -1;
    size_t done = 0;
    int error = 0;
    while (done < snapshot.size()) {
        ssize_t count = write(file, snapshot.data() + done, snapshot.size() - done);
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) {
            error = count < 0 ? errno : EIO;
            break;
        }
        done += size_t(count);
    }
    if (!error && fcntl(file, F_ADD_SEALS, F_SEAL_WRITE | F_SEAL_GROW | F_SEAL_SHRINK | F_SEAL_SEAL) < 0) error = errno;
    // Hand out the memfd itself. Re-opening it through /proc/self/fd/<n> is what
    // SELinux refuses for app domains (EACCES), and a descriptor we already own
    // needs no open check. Writes are sealed off, and the offset starts at 0.
    if (!error && lseek(file, 0, SEEK_SET) < 0) error = errno;
    if (error) {
        close(file);
        errno = error;
        return -1;
    }
    // The caller's own close-on-exec choice.
    if (!(flags & O_CLOEXEC)) {
        int descriptorFlags = fcntl(file, F_GETFD);
        if (descriptorFlags >= 0) fcntl(file, F_SETFD, descriptorFlags & ~FD_CLOEXEC);
    }
    return file;
}
int redirected(int directory, const char* path, int flags) {
    int saved = errno;
    bool eligible =
        !inHook && (flags & O_ACCMODE) == O_RDONLY && !(flags & (O_CREAT | O_TRUNC | O_APPEND | O_DIRECTORY | O_PATH));
    if (eligible && matches(directory, path)) {
        inHook = true;
        int result = openSnapshot(flags);
        int error = errno;
        if (result >= 0 && !logged.exchange(true))
            __android_log_print(ANDROID_LOG_INFO, kTag, "/proc/cpuinfo served from the profile's CPU (%zu bytes)",
                                snapshot.size());
        if (result < 0 && !failureLogged.exchange(true))
            __android_log_print(ANDROID_LOG_WARN, kTag, "cpuinfo snapshot not opened (%s); the real one is read",
                                std::strerror(error));
        inHook = false;
        if (result >= 0) {
            errno = saved;
            return result;
        }
    }
    errno = saved;
    return -1;
}
bool needsMode(int flags) { return (flags & O_CREAT) || (flags & O_TMPFILE) == O_TMPFILE; }
int openFile(const char* path, int flags, ...) {
    auto original = originalOpen.load();
    if (!original) {
        errno = ENOSYS;
        return -1;
    }
    mode_t mode = 0;
    if (needsMode(flags)) {
        va_list args;
        va_start(args, flags);
        mode = va_arg(args, int);
        va_end(args);
    }
    int result = redirected(AT_FDCWD, path, flags);
    return result >= 0 ? result : original(path, flags, mode);
}
int openAt(int directory, const char* path, int flags, ...) {
    auto original = originalOpenAt.load();
    if (!original) {
        errno = ENOSYS;
        return -1;
    }
    mode_t mode = 0;
    if (needsMode(flags)) {
        va_list args;
        va_start(args, flags);
        mode = va_arg(args, int);
        va_end(args);
    }
    int result = redirected(directory, path, flags);
    return result >= 0 ? result : original(directory, path, flags, mode);
}
int open2(const char* path, int flags) {
    auto original = originalOpen2.load();
    if (!original) {
        errno = ENOSYS;
        return -1;
    }
    int result = redirected(AT_FDCWD, path, flags);
    return result >= 0 ? result : original(path, flags);
}
int openAt2(int directory, const char* path, int flags) {
    auto original = originalOpenAt2.load();
    if (!original) {
        errno = ENOSYS;
        return -1;
    }
    int result = redirected(directory, path, flags);
    return result >= 0 ? result : original(directory, path, flags);
}
FILE* openStream(const char* path, const char* mode) {
    auto original = originalFopen.load();
    if (!original) {
        errno = ENOSYS;
        return nullptr;
    }
    if (mode && *mode == 'r' && !std::strchr(mode, '+')) {
        int flags = O_RDONLY | (std::strchr(mode, 'e') ? O_CLOEXEC : 0);
        int file = redirected(AT_FDCWD, path, flags);
        if (file >= 0) {
            FILE* stream = fdopen(file, mode);
            if (!stream) {
                int error = errno;
                close(file);
                errno = error;
            }
            return stream;
        }
    }
    return original(path, mode);
}

std::string trim(const std::string& text) {
    size_t first = 0, last = text.size();
    while (first < last && static_cast<unsigned char>(text[first]) <= ' ') ++first;
    while (last > first && static_cast<unsigned char>(text[last - 1]) <= ' ') --last;
    return text.substr(first, last - first);
}
// A whole non-negative number as Java's Long.decode reads it (0x, # or a leading 0).
bool number(const std::string& text) {
    if (text.empty()) return false;
    size_t at = text[0] == '+' ? 1 : 0;
    if (at == text.size() || text[at] == '-') return false;
    int base = 10;
    if (text.compare(at, 2, "0x") == 0 || text.compare(at, 2, "0X") == 0) {
        base = 16;
        at += 2;
    } else if (text[at] == '#') {
        base = 16;
        at += 1;
    } else if (text[at] == '0' && at + 1 < text.size()) {
        base = 8;
        at += 1;
    }
    if (at == text.size()) return false;
    errno = 0;
    char* end = nullptr;
    std::strtoll(text.c_str() + at, &end, base);
    return errno == 0 && end && *end == '\0' && text[at] != '-' && text[at] != '+';
}
template <class Fn>
void hookLibc(void* libc, const char* symbol, Fn replacement, std::atomic<Fn>& original) {
    void* target = libc ? dlsym(libc, symbol) : nullptr;
    void* backup = nullptr;
    if (!target || engine::hookFunction(target, reinterpret_cast<void*>(replacement), &backup, "device") != 0) {
        __android_log_print(ANDROID_LOG_WARN, kTag, "Cannot hook %s; opening cpuinfo that way reads the real one",
                            symbol);
        return;
    }
    original.store(reinterpret_cast<Fn>(backup));
}
}  // namespace

std::string normalizedCpuInfo(const std::string& text) {
    static const char* const kFields[] = {"processor",   "CPU implementer", "CPU architecture",
                                          "CPU variant", "CPU part",        "CPU revision"};
    std::vector<std::string> lines;
    for (size_t start = 0; start <= text.size();) {
        size_t end = text.find_first_of("\r\n", start);
        if (end == std::string::npos) end = text.size();
        lines.push_back(text.substr(start, end - start));
        if (end == text.size()) break;
        start = end + (text[end] == '\r' && end + 1 < text.size() && text[end + 1] == '\n' ? 2 : 1);
    }
    while (!lines.empty() && lines.back().empty()) lines.pop_back();
    std::vector<std::map<std::string, std::string>> processors;
    std::string out;
    for (const auto& line : lines) {
        const size_t colon = line.find(':');
        if (colon == std::string::npos) {
            out += line;
        } else {
            const std::string key = trim(line.substr(0, colon)), value = trim(line.substr(colon + 1));
            if (key == "processor") processors.emplace_back();
            if (!processors.empty()) processors.back()[key] = value;
            // The kernel's layout; some readers match the tab literally.
            out += key == "CPU architecture" ? key + ": " + value : key + "\t: " + value;
        }
        out += '\n';
    }
    if (processors.empty()) return {};
    std::set<std::string> numbers;
    for (const auto& record : processors) {
        for (const char* field : kFields) {
            auto found = record.find(field);
            if (found == record.end() || !number(found->second)) return {};
        }
        if (!numbers.insert(record.at("processor")).second) return {};
    }
    return out;
}

void serveCpuInfo(const std::string& content) {
    static std::once_flag once;
    std::call_once(once, [&content] {
        snapshot = normalizedCpuInfo(content);
        if (snapshot.empty()) {
            __android_log_print(ANDROID_LOG_WARN, kTag,
                                "The profile's cpuinfo has no usable processors; the real one is read");
            return;
        }
        __android_log_print(ANDROID_LOG_INFO, kTag, "/proc/cpuinfo set from the profile (%zu bytes)", snapshot.size());
        void* libc = dlopen("libc.so", RTLD_NOW | RTLD_LOCAL);
        hookLibc(libc, "open", openFile, originalOpen);
        hookLibc(libc, "openat", openAt, originalOpenAt);
        hookLibc(libc, "__open_2", open2, originalOpen2);
        hookLibc(libc, "__openat_2", openAt2, originalOpenAt2);
        hookLibc(libc, "fopen", openStream, originalFopen);
    });
}
}  // namespace robian::device
