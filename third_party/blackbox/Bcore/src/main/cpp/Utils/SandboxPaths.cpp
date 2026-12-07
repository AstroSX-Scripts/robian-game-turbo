#include "SandboxPaths.h"
#include "Dobby/dobby.h"
#include "engine/VirtualScreen.h"

#include <android/log.h>
#include <atomic>
#include <cerrno>
#include <cstdarg>
#include <cstring>
#include <dirent.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <mutex>
#include <set>
#include <string>
#include <vector>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/statvfs.h>
#include <unistd.h>

namespace {
struct PathRedirect {
    std::string source;
    std::string destination;
};

std::mutex redirectMutex;
std::vector<PathRedirect> redirects;
std::once_flag hooksOnce;
std::atomic<int> mappedCalls{0};

const char* mapped(const char* path, std::string& storage, const char* operation) {
    if (path == nullptr) return path;
    std::lock_guard<std::mutex> lock(redirectMutex);
    const PathRedirect* best = nullptr;
    for (const PathRedirect& redirect : redirects) {
        const std::size_t length = redirect.source.size();
        if (std::strncmp(path, redirect.source.c_str(), length) != 0 ||
            (path[length] != '\0' && path[length] != '/')) continue;
        if (best == nullptr || length > best->source.size()) best = &redirect;
    }
    if (best == nullptr) return path;
    storage.assign(best->destination);
    storage.append(path + best->source.size());
    if (mappedCalls.fetch_add(1) < 12)
        __android_log_print(ANDROID_LOG_INFO, "VirtualPathRedirect", "%s %s -> %s",
                            operation, path, storage.c_str());
    return storage.c_str();
}

int (*originalMkdir)(const char*, mode_t) = nullptr;
int (*originalMkdirAt)(int, const char*, mode_t) = nullptr;
int (*originalOpen)(const char*, int, ...) = nullptr;
int (*originalOpen64)(const char*, int, ...) = nullptr;
int (*originalOpenAt)(int, const char*, int, ...) = nullptr;
int (*originalOpenAt64)(int, const char*, int, ...) = nullptr;
int (*originalStat)(const char*, struct stat*) = nullptr;
int (*originalLstat)(const char*, struct stat*) = nullptr;
int (*originalFstatAt)(int, const char*, struct stat*, int) = nullptr;
int (*originalAccess)(const char*, int) = nullptr;
FILE* (*originalFopen)(const char*, const char*) = nullptr;
DIR* (*originalOpendir)(const char*) = nullptr;
int (*originalRename)(const char*, const char*) = nullptr;
int (*originalUnlink)(const char*) = nullptr;
int (*originalStatfs)(const char*, struct statfs*) = nullptr;
int (*originalStatvfs)(const char*, struct statvfs*) = nullptr;

int sandboxMkdir(const char* path, mode_t mode) {
    std::string storage;
    return originalMkdir(mapped(path, storage, "mkdir"), mode);
}
int sandboxMkdirAt(int dir, const char* path, mode_t mode) {
    std::string storage;
    return originalMkdirAt(dir, mapped(path, storage, "mkdirat"), mode);
}
static bool needsMode(int flags) {
    if (flags & O_CREAT) return true;
#ifdef O_TMPFILE
    return (flags & O_TMPFILE) == O_TMPFILE;
#else
    return false;
#endif
}
int sandboxOpen(const char* path, int flags, ...) {
    std::string storage;
    const char* resolved = mapped(path, storage, "open");
    if (!needsMode(flags)) return originalOpen(resolved, flags);
    va_list args; va_start(args, flags); mode_t mode = va_arg(args, mode_t); va_end(args);
    return originalOpen(resolved, flags, mode);
}
int sandboxOpen64(const char* path, int flags, ...) {
    std::string storage;
    const char* resolved = mapped(path, storage, "open64");
    if (!needsMode(flags)) return originalOpen64(resolved, flags);
    va_list args; va_start(args, flags); mode_t mode = va_arg(args, mode_t); va_end(args);
    return originalOpen64(resolved, flags, mode);
}
int sandboxOpenAt(int dir, const char* path, int flags, ...) {
    std::string storage;
    const char* resolved = mapped(path, storage, "openat");
    if (!needsMode(flags)) return originalOpenAt(dir, resolved, flags);
    va_list args; va_start(args, flags); mode_t mode = va_arg(args, mode_t); va_end(args);
    return originalOpenAt(dir, resolved, flags, mode);
}
int sandboxOpenAt64(int dir, const char* path, int flags, ...) {
    std::string storage;
    const char* resolved = mapped(path, storage, "openat64");
    if (!needsMode(flags)) return originalOpenAt64(dir, resolved, flags);
    va_list args; va_start(args, flags); mode_t mode = va_arg(args, mode_t); va_end(args);
    return originalOpenAt64(dir, resolved, flags, mode);
}
int sandboxStat(const char* path, struct stat* result) {
    std::string storage;
    return originalStat(mapped(path, storage, "stat"), result);
}
int sandboxLstat(const char* path, struct stat* result) {
    std::string storage;
    return originalLstat(mapped(path, storage, "lstat"), result);
}
int sandboxFstatAt(int dir, const char* path, struct stat* result, int flags) {
    std::string storage;
    return originalFstatAt(dir, mapped(path, storage, "fstatat"), result, flags);
}
int sandboxAccess(const char* path, int mode) {
    std::string storage;
    return originalAccess(mapped(path, storage, "access"), mode);
}
FILE* sandboxFopen(const char* path, const char* mode) {
    std::string storage;
    return originalFopen(mapped(path, storage, "fopen"), mode);
}
DIR* sandboxOpendir(const char* path) {
    std::string storage;
    return originalOpendir(mapped(path, storage, "opendir"));
}
int sandboxRename(const char* from, const char* to) {
    std::string source, destination;
    return originalRename(mapped(from, source, "rename-from"), mapped(to, destination, "rename-to"));
}
int sandboxUnlink(const char* path) {
    std::string storage;
    return originalUnlink(mapped(path, storage, "unlink"));
}

// Free and total space of a redirected path must come from its destination:
// the source usually does not exist outside the sandbox, and StatFs then
// reports 0 bytes (games refuse to save). bionic's statvfs calls statfs, so a
// call entering through statvfs is mapped there only.
thread_local bool inStatvfs = false;
int sandboxStatfs(const char* path, struct statfs* result) {
    if (inStatvfs) return originalStatfs(path, result);
    std::string storage;
    return originalStatfs(mapped(path, storage, "statfs"), result);
}
int sandboxStatvfs(const char* path, struct statvfs* result) {
    std::string storage;
    const char* resolved = mapped(path, storage, "statvfs");
    inStatvfs = true;
    const int rc = originalStatvfs(resolved, result);
    inStatvfs = false;
    return rc;
}

template<class Function>
void hook(void* libc, const char* name, void* replacement, Function& original,
          std::set<void*>& hooked) {
    void* symbol = dlsym(libc, name);
    if (!symbol || !hooked.insert(symbol).second) return;
    const int result = DobbyHook(symbol, replacement, reinterpret_cast<void**>(&original));
    if (result != 0) original = nullptr;
    __android_log_print(result == 0 ? ANDROID_LOG_INFO : ANDROID_LOG_WARN,
                        "VirtualSandbox", "Hook %s result=%d", name, result);
}

void installHooks() {
    void* libc = dlopen("libc.so", RTLD_NOW | RTLD_LOCAL);
    if (!libc) return;
    std::set<void*> hooked;
    hook(libc, "mkdir", reinterpret_cast<void*>(sandboxMkdir), originalMkdir, hooked);
    hook(libc, "mkdirat", reinterpret_cast<void*>(sandboxMkdirAt), originalMkdirAt, hooked);
    hook(libc, "open", reinterpret_cast<void*>(sandboxOpen), originalOpen, hooked);
    hook(libc, "open64", reinterpret_cast<void*>(sandboxOpen64), originalOpen64, hooked);
    hook(libc, "openat", reinterpret_cast<void*>(sandboxOpenAt), originalOpenAt, hooked);
    hook(libc, "openat64", reinterpret_cast<void*>(sandboxOpenAt64), originalOpenAt64, hooked);
    hook(libc, "stat", reinterpret_cast<void*>(sandboxStat), originalStat, hooked);
    hook(libc, "lstat", reinterpret_cast<void*>(sandboxLstat), originalLstat, hooked);
    hook(libc, "fstatat", reinterpret_cast<void*>(sandboxFstatAt), originalFstatAt, hooked);
    hook(libc, "access", reinterpret_cast<void*>(sandboxAccess), originalAccess, hooked);
    hook(libc, "fopen", reinterpret_cast<void*>(sandboxFopen), originalFopen, hooked);
    hook(libc, "opendir", reinterpret_cast<void*>(sandboxOpendir), originalOpendir, hooked);
    hook(libc, "rename", reinterpret_cast<void*>(sandboxRename), originalRename, hooked);
    hook(libc, "unlink", reinterpret_cast<void*>(sandboxUnlink), originalUnlink, hooked);
    hook(libc, "statfs", reinterpret_cast<void*>(sandboxStatfs), originalStatfs, hooked);
    hook(libc, "statvfs", reinterpret_cast<void*>(sandboxStatvfs), originalStatvfs, hooked);
    dlclose(libc);
}
}

void installNativePathRedirect(const char* source, const char* destination) {
    if (!source || !*source || !destination || !*destination) return;
    initializeVirtualShortHooks();
    {
        std::lock_guard<std::mutex> lock(redirectMutex);
        for (PathRedirect& redirect : redirects) {
            if (redirect.source == source) {
                redirect.destination = destination;
                std::call_once(hooksOnce, installHooks);
                return;
            }
        }
        redirects.push_back(PathRedirect{source, destination});
    }
    std::call_once(hooksOnce, installHooks);
}

void installSandboxPaths(const char* destination) {
    installNativePathRedirect("/sandbox", destination);
}
