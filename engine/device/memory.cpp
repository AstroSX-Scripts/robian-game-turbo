// The profile's RAM (ram>total and ram>free, in GiB) as the native side reads
// it: /proc/meminfo, sysinfo and sysconf. Without ram>free the free RAM stays
// the real one.
#include "device.h"
#include "files.h"
#include "overrides.h"
#include "../hook.h"
#include <android/log.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <sys/syscall.h>
#include <sys/sysinfo.h>
#include <unistd.h>
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <climits>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>

namespace robian::device {
namespace {
uint64_t wantedTotalKb = 0, wantedFreeKb = 0;
std::atomic<decltype(&sysinfo)> originalSysinfo{nullptr};
std::atomic<decltype(&sysconf)> originalSysconf{nullptr};

struct Ram {
    uint64_t total, available, free, buffers, cached;  // kB
};

// The real /proc/meminfo, past the hooks on libc's open.
bool readReal(std::string& text) {
    const int saved = errno;
    const int file = int(syscall(SYS_openat, AT_FDCWD, "/proc/meminfo", O_RDONLY | O_CLOEXEC));
    text.clear();
    if (file >= 0) {
        char buffer[4096];
        ssize_t count;
        while (text.size() < 64 * 1024 && (count = read(file, buffer, sizeof(buffer))) > 0)
            text.append(buffer, size_t(count));
        close(file);
    }
    errno = saved;
    return !text.empty();
}
// Where |name|'s line starts, or npos.
size_t line(const std::string& text, const char* name) {
    const size_t length = std::strlen(name);
    for (size_t at = 0; at < text.size(); at = text.find('\n', at) + 1) {
        if (!text.compare(at, length, name)) return at;
        if (text.find('\n', at) == std::string::npos) break;
    }
    return std::string::npos;
}
uint64_t value(const std::string& text, const char* name) {
    const size_t at = line(text, name);
    return at == std::string::npos ? 0 : std::strtoull(text.c_str() + at + std::strlen(name), nullptr, 10);
}
void setValue(std::string& text, const char* name, uint64_t kb) {
    const size_t at = line(text, name);
    if (at == std::string::npos) return;
    size_t end = text.find('\n', at);
    if (end == std::string::npos) end = text.size();
    char out[64];
    std::snprintf(out, sizeof(out), "%-16s%8llu kB", name, static_cast<unsigned long long>(kb));
    text.replace(at, end - at, out);
}
// What the game is told, from the real meminfo in |text|.
bool fake(const std::string& text, Ram& ram) {
    const uint64_t total = value(text, "MemTotal:"), available = value(text, "MemAvailable:");
    if (!total) return false;
    ram.total = wantedTotalKb ? wantedTotalKb : total;
    ram.available = std::min(wantedFreeKb ? wantedFreeKb : available, ram.total);
    // The parts of the free RAM keep their share of it.
    const double scale = available ? double(ram.available) / double(available) : 1.0;
    auto part = [&](const char* name) {
        const uint64_t real = value(text, name);
        return ram.available == available ? real : std::min(uint64_t(double(real) * scale), ram.available);
    };
    ram.free = part("MemFree:");
    ram.buffers = part("Buffers:");
    ram.cached = part("Cached:");
    return true;
}
bool meminfo(std::string& text) {
    Ram ram;
    if (!readReal(text) || !fake(text, ram)) return false;
    setValue(text, "MemTotal:", ram.total);
    setValue(text, "MemAvailable:", ram.available);
    setValue(text, "MemFree:", ram.free);
    setValue(text, "Buffers:", ram.buffers);
    setValue(text, "Cached:", ram.cached);
    return true;
}
int fakeSysinfo(struct sysinfo* info) {
    auto original = originalSysinfo.load();
    if (!original) {
        errno = ENOSYS;
        return -1;
    }
    const int result = original(info);
    std::string text;
    Ram ram;
    if (result != 0 || !readReal(text) || !fake(text, ram)) return result;
    uint64_t unit = info->mem_unit ? info->mem_unit : 1;
    // 32 bits of bytes end at 4 GiB: count in pages then, every field alike.
    if (ram.total * 1024 / unit > ULONG_MAX) {
        const uint64_t page = 4096;
        for (auto* field : {&info->sharedram, &info->totalswap, &info->freeswap, &info->totalhigh, &info->freehigh})
            *field = static_cast<__kernel_ulong_t>(uint64_t(*field) * unit / page);
        unit = page;
        info->mem_unit = static_cast<unsigned>(unit);
    }
    info->totalram = static_cast<__kernel_ulong_t>(ram.total * 1024 / unit);
    info->freeram = static_cast<__kernel_ulong_t>(ram.free * 1024 / unit);
    info->bufferram = static_cast<__kernel_ulong_t>(ram.buffers * 1024 / unit);
    return result;
}
long fakeSysconf(int name) {
    auto original = originalSysconf.load();
    if (!original) {
        errno = ENOSYS;
        return -1;
    }
    if (name == _SC_PHYS_PAGES || name == _SC_AVPHYS_PAGES) {
        std::string text;
        Ram ram;
        const long page = original(_SC_PAGESIZE);
        if (page > 0 && readReal(text) && fake(text, ram))
            return long((name == _SC_PHYS_PAGES ? ram.total : ram.available) * 1024 / uint64_t(page));
    }
    return original(name);
}
template <class Fn>
void hook(void* libc, const char* symbol, Fn replacement, std::atomic<Fn>& original) {
    void* target = libc ? dlsym(libc, symbol) : nullptr;
    void* backup = nullptr;
    if (!target || engine::hookFunction(target, reinterpret_cast<void*>(replacement), &backup, "device") != 0) {
        __android_log_print(ANDROID_LOG_WARN, "VirtualDevice", "Cannot hook %s; it tells the real RAM", symbol);
        return;
    }
    original.store(reinterpret_cast<Fn>(backup));
}
}  // namespace

void serveMemory() {
    static std::once_flag once;
    std::call_once(once, [] {
        auto kilobytes = [](const char* name) {
            const Rule* rule = find(Kind::Ram, name);
            return rule ? std::strtoull(rule->value.c_str(), nullptr, 10) << 20 : 0;
        };
        wantedTotalKb = kilobytes("total");
        wantedFreeKb = kilobytes("free");
        if (!wantedTotalKb && !wantedFreeKb) return;
        __android_log_print(ANDROID_LOG_INFO, "VirtualDevice", "RAM set from the profile: total %llu MB, free %llu MB",
                            static_cast<unsigned long long>(wantedTotalKb >> 10),
                            static_cast<unsigned long long>(wantedFreeKb >> 10));
        serveProcFile("meminfo", meminfo);
        void* libc = dlopen("libc.so", RTLD_NOW | RTLD_LOCAL);
        hook(libc, "sysinfo", fakeSysinfo, originalSysinfo);
        hook(libc, "sysconf", fakeSysconf, originalSysconf);
    });
}
}  // namespace robian::device
