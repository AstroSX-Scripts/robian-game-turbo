#pragma once
#include <string>

// Copies the game process's log lines into a file of its session, so lines a
// system log quota drops still reach the saved log. Every environment uses it.
namespace robian::engine {
void copyLogTo(const char* path);
// Copies it into a new <start>.log in |folder| (made if missing), keeping the
// ten newest logs there: the layout the app's menus list and share. Goes on
// beside copyLogTo.
void startSessionLog(const std::string& folder);
}  // namespace robian::engine
