// The served files (files.h): one hook on each of libc's open calls for all of them.
#include "files.h"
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
#include <cstring>
#include <mutex>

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
std::atomic<bool> failureLogged{false};
thread_local bool inHook = false;
struct Served {
    const char* name;
    Content content;
};
// Filled as the game starts; the count publishes an entry to the hooks.
Served served[4];
std::atomic<size_t> servedCount{0};

// The served file that |path| names, or nullptr.
const Served* matches(int directory, const char* path) {
    const size_t count = servedCount.load(std::memory_order_acquire);
    if (!path || !count) return nullptr;
    const bool absolute = !std::strncmp(path, "/proc/", 6);
    const char* name = absolute ? path + 6 : path;
    const Served* found = nullptr;
    for (size_t i = 0; i < count && !found; ++i)
        if (!std::strcmp(name, served[i].name)) found = &served[i];
    if (!found || absolute) return found;
    char resolved[256];
    if (directory == AT_FDCWD)
        return getcwd(resolved, sizeof(resolved)) && !std::strcmp(resolved, "/proc") ? found : nullptr;
    char link[64];
    std::snprintf(link, sizeof(link), "/proc/self/fd/%d", directory);
    ssize_t length = readlink(link, resolved, sizeof(resolved) - 1);
    if (length < 0) return nullptr;
    resolved[length] = 0;
    return !std::strcmp(resolved, "/proc") ? found : nullptr;
}
int openSnapshot(const char* name, const std::string& snapshot, int flags) {
    int file = int(syscall(SYS_memfd_create, name, MFD_CLOEXEC | MFD_ALLOW_SEALING));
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
    const Served* found = eligible ? matches(directory, path) : nullptr;
    if (found) {
        inHook = true;
        std::string text;
        int result = -1;
        if (found->content(text)) {
            result = openSnapshot(found->name, text, flags);
            if (result < 0 && !failureLogged.exchange(true))
                __android_log_print(ANDROID_LOG_WARN, kTag, "/proc/%s not served (%s); the real one is read",
                                    found->name, std::strerror(errno));
        }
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

template <class Fn>
void hookLibc(void* libc, const char* symbol, Fn replacement, std::atomic<Fn>& original) {
    void* target = libc ? dlsym(libc, symbol) : nullptr;
    void* backup = nullptr;
    if (!target || engine::hookFunction(target, reinterpret_cast<void*>(replacement), &backup, "device") != 0) {
        __android_log_print(ANDROID_LOG_WARN, kTag, "Cannot hook %s; a file opened that way is the real one",
                            symbol);
        return;
    }
    original.store(reinterpret_cast<Fn>(backup));
}
}  // namespace

void serveProcFile(const char* name, Content content) {
    static std::mutex mutex;
    std::lock_guard<std::mutex> lock(mutex);
    const size_t count = servedCount.load(std::memory_order_relaxed);
    if (count == sizeof(served) / sizeof(served[0])) return;
    served[count] = {name, content};
    servedCount.store(count + 1, std::memory_order_release);
    if (count) return;
    void* libc = dlopen("libc.so", RTLD_NOW | RTLD_LOCAL);
    hookLibc(libc, "open", openFile, originalOpen);
    hookLibc(libc, "openat", openAt, originalOpenAt);
    hookLibc(libc, "__open_2", open2, originalOpen2);
    hookLibc(libc, "__openat_2", openAt2, originalOpenAt2);
    hookLibc(libc, "fopen", openStream, originalFopen);
}
}  // namespace robian::device
