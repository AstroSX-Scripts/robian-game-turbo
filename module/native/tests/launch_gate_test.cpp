// Local test: which starts of a game the module takes part in.
//   clang++ -std=c++17 -I module/native/src module/native/tests/launch_gate_test.cpp -o /tmp/t && /tmp/t <empty folder>
#undef NDEBUG
#include "launch_gate.h"
#include <cassert>
#include <cstdio>
#include <fstream>

int main(int argc, char** argv) {
    assert(argc == 2);
    const std::string folder = std::string(argv[1]) + "/", game = "com.example.game";
    const time_t now = time(nullptr);
    using game_module::openedByApp;
    assert(!openedByApp(folder, game, now));
    assert(!openedByApp(folder + "missing/", game, now));

    std::ofstream(folder + game + ".launch") << "";
    assert(openedByApp(folder, game, now));
    assert(!openedByApp(folder, game + "2", now) && !openedByApp(folder, "com.example", now));
    assert(!openedByApp(folder, game, now + 60));   // opened from elsewhere later on
    assert(!openedByApp(folder, game, now - 3600));  // the clock was set back
    remove((folder + game + ".launch").c_str());

    std::ofstream(folder + game + ".visible.123") << "1\n";
    assert(openedByApp(folder, game, now));  // another process of the running game
    assert(!openedByApp(folder, "com.example", now) && !openedByApp(folder, "com.example.gam", now));
    assert(!openedByApp(folder, game, now + 60));  // left by a run that ended badly
    remove((folder + game + ".visible.123").c_str());
    puts("PASS: launch gate");
}
