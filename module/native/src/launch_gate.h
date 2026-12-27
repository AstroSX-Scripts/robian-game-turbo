// Whether the module takes part in a game that starts: the app opened it, or its Auto start is on
#pragma once
#include <dirent.h>
#include <sys/stat.h>
#include <ctime>
#include <string>

namespace game_module {
// The app writes <package>.launch right before it opens the game.
constexpr int launchSeconds = 15;
// <package>.visible.<pid> is written every second while a process of the game runs with the module.
constexpr int runningSeconds = 4;

inline bool writtenWithin(const std::string& path, int seconds, time_t now) {
    struct stat info{};
    if (lstat(path.c_str(), &info) != 0 || !S_ISREG(info.st_mode)) return false;
    return info.st_mtime <= now + 1 && now - info.st_mtime <= seconds;
}
// |directory| is the app's config folder, with the trailing slash.
inline bool openedByApp(const std::string& directory, const std::string& package, time_t now = time(nullptr)) {
    if (writtenWithin(directory + package + ".launch", launchSeconds, now)) return true;
    // A game's other processes can start much later than its first one.
    DIR* folder = opendir(directory.c_str());
    if (!folder) return false;
    const std::string prefix = package + ".visible.";
    bool running = false;
    while (const dirent* entry = running ? nullptr : readdir(folder))
        running = std::string(entry->d_name).compare(0, prefix.size(), prefix) == 0 &&
                  writtenWithin(directory + entry->d_name, runningSeconds, now);
    closedir(folder);
    return running;
}
}  // namespace game_module
