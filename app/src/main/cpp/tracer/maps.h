// Reads /proc/PID/maps and turns module+offset into addresses
#pragma once

#include <cstdint>
#include <string>
#include <vector>

struct Mapping {
    uint64_t start;
    uint64_t end;
    uint64_t offset;
    bool readable;
    std::string path;
};

std::vector<Mapping> parse_maps(const std::string& text);
std::vector<Mapping> read_maps(int pid);
std::string mapping_name(const std::string& path);
bool resolve_location(const std::vector<Mapping>& maps, const std::string& module, uint64_t offset, uint64_t* address);
const Mapping* find_mapping(const std::vector<Mapping>& maps, uint64_t address);
std::string describe_address(const std::vector<Mapping>& maps, uint64_t address);
