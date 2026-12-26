#include "thermal.h"
#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <fstream>
#include <sstream>

namespace fgtest {
namespace {

const char* kKgsl = "/sys/class/kgsl/kgsl-3d0/";

bool readText(const std::string& path, std::string& out) {
    std::ifstream file(path);
    if (!file) return false;
    std::getline(file, out);
    return true;
}

long readLong(const std::string& path) {
    std::string text;
    if (!readText(path, text)) return -1;
    char* end = nullptr;
    const long value = std::strtol(text.c_str(), &end, 10);
    return end == text.c_str() ? -1 : value;
}

// The highest frequency in a space-separated list (available frequencies).
long maxOfList(const std::string& path) {
    std::string text;
    if (!readText(path, text)) return -1;
    std::istringstream in(text);
    long best = -1, v = 0;
    while (in >> v) best = std::max(best, v);
    return best;
}

// Hottest zone whose type matches one of the words (millidegrees → °C).
double hottest(const std::vector<std::string>& words) {
    double best = -1;
    DIR* dir = opendir("/sys/class/thermal");
    if (!dir) return -1;
    while (dirent* entry = readdir(dir)) {
        if (std::strncmp(entry->d_name, "thermal_zone", 12) != 0) continue;
        const std::string base = std::string("/sys/class/thermal/") + entry->d_name + "/";
        std::string type;
        if (!readText(base + "type", type)) continue;
        bool match = false;
        for (const auto& w : words) match = match || type.find(w) != std::string::npos;
        if (!match) continue;
        const long milli = readLong(base + "temp");
        if (milli > -100000 && milli < 200000) best = std::max(best, milli / 1000.0);
    }
    closedir(dir);
    return best;
}

}  // namespace

GpuReading readGpu() {
    GpuReading r;
    const std::string k = kKgsl;
    r.clockHz = readLong(k + "gpuclk");
    if (r.clockHz < 0) r.clockHz = readLong(k + "devfreq/cur_freq");
    r.maxClockHz = readLong(k + "max_gpuclk");
    if (r.maxClockHz < 0) r.maxClockHz = readLong(k + "devfreq/max_freq");
    r.topClockHz = maxOfList(k + "gpu_available_frequencies");
    if (r.topClockHz < 0) r.topClockHz = maxOfList(k + "devfreq/available_frequencies");
    const long busy = readLong(k + "gpu_busy_percentage");
    if (busy >= 0) r.busyPercent = int(busy);
    const long level = readLong(k + "thermal_pwrlevel");
    if (level >= 0) r.thermalLevel = int(level);
    r.gpuTempC = hottest({"gpu", "GPU"});
    r.cpuTempC = hottest({"cpu", "CPU"});
    return r;
}

std::string describe(const GpuReading& r) {
    char text[256];
    std::snprintf(text, sizeof text, "GPU %s MHz (limit %s, top %s), busy %s, thermal level %s, GPU %s C, CPU %s C",
                  r.clockHz >= 0 ? std::to_string(r.clockHz / 1000000).c_str() : "?",
                  r.maxClockHz >= 0 ? std::to_string(r.maxClockHz / 1000000).c_str() : "?",
                  r.topClockHz >= 0 ? std::to_string(r.topClockHz / 1000000).c_str() : "?",
                  r.busyPercent >= 0 ? (std::to_string(r.busyPercent) + "%").c_str() : "?",
                  r.thermalLevel >= 0 ? std::to_string(r.thermalLevel).c_str() : "?",
                  r.gpuTempC >= 0 ? std::to_string(int(r.gpuTempC)).c_str() : "?",
                  r.cpuTempC >= 0 ? std::to_string(int(r.cpuTempC)).c_str() : "?");
    return text;
}

std::vector<std::string> gpuSources() {
    std::vector<std::string> out;
    const char* files[] = {"gpuclk",           "max_gpuclk",      "gpu_available_frequencies", "gpu_busy_percentage",
                           "thermal_pwrlevel", "devfreq/cur_freq"};
    for (const char* f : files) {
        const std::string path = std::string(kKgsl) + f;
        std::ifstream file(path);
        out.push_back(path + (file ? ": readable" : std::string(": ") + std::strerror(errno)));
    }
    return out;
}

}  // namespace fgtest
