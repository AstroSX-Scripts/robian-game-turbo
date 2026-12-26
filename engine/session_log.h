#pragma once

// Copies the game process's log lines into a file of its session, so lines a
// system log quota drops still reach the saved log. Every environment uses it.
namespace robian::engine {
void copyLogTo(const char* path);
}  // namespace robian::engine
