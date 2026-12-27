// /proc/cpuinfo as the profile's CPU: the app's cpuinfo_<package> file, served
// from memory (files.h).
#include "device.h"
#include "files.h"
#include <android/log.h>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <set>
#include <vector>

namespace robian::device {
namespace {
constexpr const char* kTag = "VirtualDevice";
std::string snapshot;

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
        serveProcFile("cpuinfo", [](std::string& text) {
            text = snapshot;
            return true;
        });
    });
}
}  // namespace robian::device
