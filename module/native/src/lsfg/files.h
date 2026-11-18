#pragma once
#include "config.h"
#include <cstddef>
#include <string>
#include <vector>

namespace rtx::lsfg {
struct DllFile {
    int descriptor = -1;
    size_t size = 0;
    uint32_t user = 0;
    std::string path, key;
    DllFile() = default;
    DllFile(const DllFile &) = delete;
    DllFile &operator=(const DllFile &) = delete;
    ~DllFile();
};
bool openDll(const Config &config, uint32_t user, DllFile &file);
bool readDll(const DllFile &file, std::vector<uint8_t> &bytes);
}
