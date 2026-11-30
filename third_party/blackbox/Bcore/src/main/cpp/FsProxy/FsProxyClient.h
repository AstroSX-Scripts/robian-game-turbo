#pragma once

#include <string>
#include <vector>

void installFsProxy(const char* socketName, const char* storageRoot,
                    const std::vector<std::string>& roots);

void clearFsProxy();
