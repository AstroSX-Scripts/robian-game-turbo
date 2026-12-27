// Text files served to the game from memory, through libc's open calls.
#pragma once
#include <string>

namespace robian::device {
// Makes the next text of a file into |content|; false leaves the real file to be read.
using Content = bool (*)(std::string& content);
// Serves |content| for /proc/|name|, made anew at every open. |name| must outlive the process.
void serveProcFile(const char* name, Content content);
}  // namespace robian::device
