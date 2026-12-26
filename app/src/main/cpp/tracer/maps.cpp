// Reads /proc/PID/maps and turns module+offset into addresses
#include "maps.h"

#include <cinttypes>
#include <cstdio>
#include <fstream>
#include <sstream>

std::vector<Mapping> parse_maps(const std::string& text) {
    std::vector<Mapping> maps;
    std::istringstream input(text);
    std::string line;
    while (std::getline(input, line)) {
        uint64_t start, end, offset;
        char perms[8] = {};
        int consumed = 0;
        if (sscanf(line.c_str(), "%" SCNx64 "-%" SCNx64 " %7s %" SCNx64 " %*s %*s%n", &start, &end, perms, &offset,
                   &consumed) < 4)
            continue;
        std::string path = line.substr(consumed);
        size_t first = path.find_first_not_of(' ');
        path = first == std::string::npos ? "" : path.substr(first);
        maps.push_back({start, end, offset, perms[0] == 'r', path});
    }
    return maps;
}

std::vector<Mapping> read_maps(int pid) {
    std::ifstream file("/proc/" + std::to_string(pid) + "/maps");
    std::stringstream text;
    text << file.rdbuf();
    return parse_maps(text.str());
}

std::string mapping_name(const std::string& path) {
    std::string name = path;
    const std::string deleted = " (deleted)";
    if (name.size() > deleted.size() && name.compare(name.size() - deleted.size(), deleted.size(), deleted) == 0) {
        name.resize(name.size() - deleted.size());
    }
    if (name.rfind("[anon:", 0) == 0 && name.back() == ']') return name.substr(6, name.size() - 7);
    if (name.rfind("/memfd:", 0) == 0) return name.substr(7);
    if (!name.empty() && name[0] == '/') return name.substr(name.rfind('/') + 1);
    return name;
}

static bool same_module(const Mapping& mapping, const std::string& module) {
    return !mapping.path.empty() && (mapping.path == module || mapping_name(mapping.path) == module);
}

bool resolve_location(const std::vector<Mapping>& maps, const std::string& module, uint64_t offset, uint64_t* address) {
    if (module.empty()) {
        *address = offset;
        return true;
    }
    const Mapping* first = nullptr;
    for (const Mapping& mapping : maps) {
        if (same_module(mapping, module) && (!first || mapping.start < first->start)) first = &mapping;
    }
    if (!first) return false;
    *address = first->start - first->offset + offset;
    return true;
}

const Mapping* find_mapping(const std::vector<Mapping>& maps, uint64_t address) {
    for (const Mapping& mapping : maps) {
        if (address >= mapping.start && address < mapping.end) return &mapping;
    }
    return nullptr;
}

std::string describe_address(const std::vector<Mapping>& maps, uint64_t address) {
    char text[512];
    const Mapping* mapping = find_mapping(maps, address);
    if (!mapping || mapping->path.empty()) {
        snprintf(text, sizeof(text), "0x%" PRIx64, address);
        return text;
    }
    std::string name = mapping_name(mapping->path);
    uint64_t base = 0;
    resolve_location(maps, name, 0, &base);
    snprintf(text, sizeof(text), "%s+0x%" PRIx64, name.c_str(), address - base);
    return text;
}
