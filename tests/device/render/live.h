// The cases of live.cpp: settings changed while a game runs.
#pragma once
#include <string>
#include <vector>

namespace render {
// The games they run on, and their names.
const std::vector<std::string>& liveDraws();
std::vector<std::string> liveNames();
// In a process of its own. 0 when every phase was right.
int runLive(const std::string& draw, const std::string& name);
}  // namespace render
