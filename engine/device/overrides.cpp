#include "overrides.h"
#include "device.h"
#include "../engine.h"
#include <android/log.h>
#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <utility>

namespace robian::device {
#define DEVICE_WARN(...) __android_log_print(ANDROID_LOG_WARN, "VirtualDevice", __VA_ARGS__)
namespace {
Config current;
std::string_view trim(std::string_view text) {
    auto first = text.find_first_not_of(" \t\r\n");
    if (first == text.npos) return {};
    return text.substr(first, text.find_last_not_of(" \t\r\n") - first + 1);
}
bool valid(const Rule& rule) {
    if (uint32_t(rule.kind) > uint32_t(Kind::Ram) || rule.name.empty() || rule.name.size() > 127 ||
        rule.value.size() > (rule.kind == Kind::Property ? 91 : 1024) || rule.value.find('\0') != rule.value.npos)
        return false;
    if (rule.kind == Kind::Ram) {
        // A whole number of GiB from 1 to 96.
        const bool digits = !rule.value.empty() && rule.value.size() <= 2 &&
                            rule.value.find_first_not_of("0123456789") == rule.value.npos;
        const int size = digits ? std::atoi(rule.value.c_str()) : 0;
        return (rule.name == "total" || rule.name == "free") && size >= 1 && size <= 96;
    }
    for (unsigned char c : rule.name)
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '_' ||
              c == '-' || (rule.kind != Kind::Property && c == ':')))
            return false;
    return true;
}
void put(std::string& out, uint32_t value) {
    for (unsigned shift = 0; shift < 32; shift += 8) out.push_back(char(value >> shift));
}
bool take(std::string_view& data, uint32_t& value) {
    if (data.size() < 4) return false;
    value = 0;
    for (unsigned i = 0; i < 4; ++i) value |= uint32_t(static_cast<unsigned char>(data[i])) << (8 * i);
    data.remove_prefix(4);
    return true;
}
}  // namespace
bool parseLine(std::string_view line, Config& rules) {
    line = trim(line);
    if (line.empty() || line.front() == '#') return false;
    auto arrow = line.find('>');
    if (arrow == line.npos) return false;
    std::string prefix(trim(line.substr(0, arrow)));
    std::transform(prefix.begin(), prefix.end(), prefix.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    Kind kind;
    if (prefix == "prop")
        kind = Kind::Property;
    else if (prefix == "ram")
        kind = Kind::Ram;
    else if (prefix == "settings.system")
        kind = Kind::System;
    else if (prefix == "settings.global")
        kind = Kind::Global;
    else if (prefix == "settings.secure")
        kind = Kind::Secure;
    else {
        if (prefix.compare(0, 9, "settings.") != 0) return false;
        DEVICE_WARN("[Overrides] unsupported settings namespace");
        return true;
    }
    line.remove_prefix(arrow + 1);
    auto equal = line.find('=');
    if (equal == line.npos) {
        DEVICE_WARN("[Overrides] missing assignment");
        return true;
    }
    auto value = trim(line.substr(equal + 1));
    if (value.size() >= 2 &&
        ((value.front() == '"' && value.back() == '"') || (value.front() == '\'' && value.back() == '\'')))
        value = value.substr(1, value.size() - 2);
    // 0 is the phone's own RAM.
    if (kind == Kind::Ram && value == "0") return true;
    Rule rule{kind, std::string(trim(line.substr(0, equal))), std::string(value)};
    if (!valid(rule)) {
        DEVICE_WARN("[Overrides] invalid name or oversized value; rule skipped");
        return true;
    }
    auto found = std::find_if(rules.begin(), rules.end(), [&](const Rule& existing) {
        return existing.kind == kind && existing.name == rule.name;
    });
    if (found != rules.end())
        *found = std::move(rule);
    else if (rules.size() < maxRules)
        rules.push_back(std::move(rule));
    else
        DEVICE_WARN("[Overrides] rule limit reached; rule skipped");
    return true;
}
std::string encode(const Config& rules) {
    std::string out;
    for (const auto& rule : rules) {
        put(out, uint32_t(rule.kind));
        put(out, uint32_t(rule.name.size()));
        put(out, uint32_t(rule.value.size()));
        out.append(rule.name);
        out.append(rule.value);
    }
    return out;
}
bool decode(std::string_view data, Config& rules) {
    rules.clear();
    if (data.size() > maxWireBytes) return false;
    while (!data.empty()) {
        uint32_t kind = 0, name = 0, value = 0;
        if (rules.size() == maxRules || !take(data, kind) || !take(data, name) || !take(data, value) ||
            name > data.size() || value > data.size() - name)
            return false;
        Rule rule{Kind(kind), std::string(data.substr(0, name)), std::string(data.substr(name, value))};
        if (!valid(rule)) return false;
        for (const auto& existing : rules)
            if (existing.kind == rule.kind && existing.name == rule.name) return false;
        rules.push_back(std::move(rule));
        data.remove_prefix(size_t(name) + value);
    }
    return true;
}
void setConfig(Config rules) { current = std::move(rules); }
const Config& config() { return current; }
const Rule* find(Kind kind, const char* name) {
    if (!name) return nullptr;
    for (const auto& rule : current)
        if (rule.kind == kind && rule.name == name) return &rule;
    return nullptr;
}
size_t count(Kind kind) {
    return size_t(std::count_if(current.begin(), current.end(), [&](const Rule& rule) { return rule.kind == kind; }));
}
void configure(const std::string& profile) {
    static std::once_flag once;
    std::call_once(once, [&profile] {
        if (!current.empty()) return;
        Config rules;
        for (const auto& [key, value] : engine::profileEntries(profile)) parseLine(key + "=" + value, rules);
        current = std::move(rules);
    });
}
}  // namespace robian::device
