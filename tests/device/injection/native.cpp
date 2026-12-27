// Looks for the engine from native code: passes when nothing is found before it starts and every hook after
#include <dlfcn.h>
#include <fcntl.h>
#include <unistd.h>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace {
struct Mapping {
    uintptr_t start = 0, end = 0;
    uint64_t offset = 0;
    std::string rights, path;
    bool code() const { return rights.size() > 2 && rights[2] == 'x'; }
};
std::vector<Mapping> mappings() {
    std::vector<Mapping> all;
    std::ifstream file("/proc/self/maps");
    for (std::string line; std::getline(file, line);) {
        Mapping m;
        std::string range, device, inode;
        std::istringstream parts(line);
        parts >> range >> m.rights >> std::hex >> m.offset >> device >> inode >> std::ws;
        std::getline(parts, m.path);
        const size_t dash = range.find('-');
        m.start = std::stoull(range.substr(0, dash), nullptr, 16);
        m.end = std::stoull(range.substr(dash + 1), nullptr, 16);
        all.push_back(m);
    }
    return all;
}

struct Range {
    uintptr_t start, end;
};
struct Changes {
    std::vector<Range> ranges;  // code that is not what its file holds
    int files = 0;              // mappings compared
    bool at(uintptr_t address) const {
        for (const Range& r : ranges)
            if (address < r.end && address + 16 > r.start) return true;
        return false;
    }
};
// Compares the code of the phone's own libraries in memory with their files.
Changes changedCode() {
    Changes changes;
    const int memory = open("/proc/self/mem", O_RDONLY | O_CLOEXEC);
    for (const Mapping& m : mappings()) {
        if (!m.code()) continue;
        if (m.path.rfind("/system/", 0) && m.path.rfind("/apex/", 0) && m.path.rfind("/vendor/", 0)) continue;
        if (m.path.size() < 3 || m.path.compare(m.path.size() - 3, 3, ".so")) continue;
        const int file = open(m.path.c_str(), O_RDONLY | O_CLOEXEC);
        if (file < 0) continue;
        const size_t size = m.end - m.start;
        std::vector<unsigned char> loaded(size), original(size);
        const ssize_t inMemory = pread64(memory, loaded.data(), size, off64_t(m.start));
        const ssize_t inFile = pread64(file, original.data(), size, off64_t(m.offset));
        close(file);
        if (inMemory != ssize_t(size) || inFile <= 0) continue;
        ++changes.files;
        for (size_t i = 0; i < size_t(inFile); ++i) {
            if (loaded[i] == original[i]) continue;
            const uintptr_t address = m.start + i;
            if (!changes.ranges.empty() && address <= changes.ranges.back().end + 4)
                changes.ranges.back().end = address + 1;
            else
                changes.ranges.push_back({address, address + 1});
        }
    }
    close(memory);
    return changes;
}
bool engineLoaded() {
    for (const Mapping& m : mappings())
        if (m.path.find("librender_engine.so") != std::string::npos) return true;
    return false;
}
int failures = 0;
void expect(bool good, const std::string& what) {
    if (good) return;
    ++failures;
    std::printf("  %s\n", what.c_str());
}
std::string nameOf(uintptr_t address) {
    Dl_info info{};
    return dladdr(reinterpret_cast<void*>(address), &info) && info.dli_sname ? info.dli_sname : "a function";
}
}  // namespace

int main(int count, char** arguments) {
    if (count < 4) return 2;
    const char *library = arguments[1], *name = arguments[2], *profile = arguments[3];
    // Loaded by the program itself first, as a game does: the same code is compared before and after.
    for (const char* own : {"libEGL.so", "libGLESv2.so", "libGLESv3.so", "libvulkan.so", "liblog.so"})
        dlopen(own, RTLD_NOW);
    const Changes before = changedCode();
    expect(before.files > 0, "no library could be compared with its file");
    expect(before.ranges.empty(), "changed code found before the engine was there");
    expect(!engineLoaded(), "the engine's library found before it was loaded");

    void* host = dlopen(library, RTLD_NOW);
    if (!host) {
        std::printf("[ FAIL ] native/%s: %s\n", name, dlerror());
        return 1;
    }
    expect(engineLoaded(), "the engine's library is loaded and was not found");
    expect(changedCode().ranges.empty(), "changed code found though the engine has not started");

    const auto start = reinterpret_cast<int (*)(const char*)>(dlsym(host, "injectionStart"));
    const auto hooked = reinterpret_cast<int (*)(uintptr_t*, int)>(dlsym(host, "injectionHooked"));
    if (!start || !hooked) return 2;
    expect(start(profile), "the engine did not start");
    std::vector<uintptr_t> targets(hooked(nullptr, 0));
    hooked(targets.data(), int(targets.size()));
    const Changes after = changedCode();
    int found = 0;
    for (uintptr_t target : targets) {
        const bool seen = after.at(target);
        found += seen;
        expect(seen, "not found: the hook on " + nameOf(target));
    }
    expect(!targets.empty(), "the engine hooked nothing: there was nothing to find");
    std::printf("[ %s ] native/%s: %d of %zu hooks found\n", failures ? "FAIL" : " OK ", name, found, targets.size());
    std::fflush(stdout);
    // The hooks stay in the libraries: leave without tearing them down.
    _exit(failures ? 1 : 0);
}
