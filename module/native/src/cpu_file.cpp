#include "cpu_file.h"
#include "hooks.h"
#include "settings.h"
#include "log.h"
#include <atomic>
#include <cstdarg>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <linux/memfd.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <utility>

namespace game_module::cpu {
namespace {
using Open = int (*)(const char*, int, ...);
using OpenAt = int (*)(int, const char*, int, ...);
using Open2 = int (*)(const char*, int);
using OpenAt2 = int (*)(int, const char*, int);
Original<Open> originalOpen;
Original<OpenAt> originalOpenAt;
Original<Open2> originalOpen2;
Original<OpenAt2> originalOpenAt2;
Original<decltype(&fopen)> originalFopen;
std::string snapshot;
bool snapshotReady = false;
std::atomic<bool> logged{false}, failureLogged{false};
thread_local bool inHook = false;

bool readFile(const std::string& path, std::string& content, int& error) {
    int file = open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (file < 0) {
        error = errno;
        return false;
    }
    struct stat st {};
    error = fstat(file, &st)                                           ? errno
            : !S_ISREG(st.st_mode)                                     ? EINVAL
            : st.st_size < 0 || uint64_t(st.st_size) > maxContentBytes ? EFBIG
                                                                       : 0;
    content.clear();
    char buffer[4096];
    while (!error) {
        ssize_t count = read(file, buffer, sizeof(buffer));
        if (count < 0 && errno == EINTR) continue;
        if (count < 0) {
            error = errno;
            break;
        }
        if (!count) break;
        if (content.size() + size_t(count) > maxContentBytes) {
            error = EFBIG;
            break;
        }
        content.append(buffer, size_t(count));
    }
    close(file);
    if (error) content.clear();
    return !error;
}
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
            MODULE_INFO("[CpuFile] redirected /proc/cpuinfo -> /sdcard/cpuinfo snapshot bytes=%zu", snapshot.size());
        if (result < 0 && !failureLogged.exchange(true))
            MODULE_WARN("[CpuFile] snapshot open failed errno=%d (%s); original cpuinfo retained", error,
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
    auto original = originalOpen.get();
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
    auto original = originalOpenAt.get();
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
    auto original = originalOpen2.get();
    if (!original) {
        errno = ENOSYS;
        return -1;
    }
    int result = redirected(AT_FDCWD, path, flags);
    return result >= 0 ? result : original(path, flags);
}
int openAt2(int directory, const char* path, int flags) {
    auto original = originalOpenAt2.get();
    if (!original) {
        errno = ENOSYS;
        return -1;
    }
    int result = redirected(directory, path, flags);
    return result >= 0 ? result : original(directory, path, flags);
}
FILE* openStream(const char* path, const char* mode) {
    auto original = originalFopen.get();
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
}  // namespace
bool readContent(uint32_t user, std::string& content) {
    content.clear();
    int error = 0;
    if (user == 0 && readFile("/sdcard/cpuinfo", content, error)) return true;
    std::string path = "/data/media/" + std::to_string(user) + "/cpuinfo";
    if (readFile(path, content, error)) return true;
    MODULE_WARN("[CpuFile] cannot read cpuinfo for user=%u errno=%d (%s); original cpuinfo retained", user, error,
                std::strerror(error));
    return false;
}
bool readPath(const std::string& path, std::string& content) {
    content.clear();
    int error = 0;
    if (readFile(path, content, error) && !content.empty()) return true;
    if (error && error != ENOENT)
        MODULE_WARN("[CpuFile] cannot read %s errno=%d (%s)", path.c_str(), error, std::strerror(error));
    content.clear();
    return false;
}
void setContent(std::string content, bool ready) {
    snapshot = std::move(content);
    snapshotReady = ready;
}
void registerHooks() {
    if (!settings().cpuFile) return;
    if (!snapshotReady) {
        MODULE_WARN("[CpuFile] CPU_FILE=true but no readable snapshot; original cpuinfo retained");
        return;
    }
    MODULE_INFO("[CpuFile] prepared /sdcard/cpuinfo snapshot bytes=%zu; libc file redirection requested",
                snapshot.size());
    addHook(hook("libc.so", "open", openFile, originalOpen));
    addHook(hook("libc.so", "openat", openAt, originalOpenAt));
    addHook(hook("libc.so", "__open_2", open2, originalOpen2));
    addHook(hook("libc.so", "__openat_2", openAt2, originalOpenAt2));
    addHook(hook("libc.so", "fopen", openStream, originalFopen));
}
}  // namespace game_module::cpu
