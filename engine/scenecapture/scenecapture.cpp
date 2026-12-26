// SceneCapture's switch (see scenecapture.h).
#include "scenecapture.h"
#include <atomic>
#include <sstream>
#ifdef __ANDROID__
#include <sys/system_properties.h>
#endif

namespace robian::scene_capture {
namespace {
std::atomic<bool> gEnabled{false};
}

bool wantedBy(const std::string& profile) {
#ifdef __ANDROID__
    char property[PROP_VALUE_MAX] = {};
    if (__system_property_get("debug.robian.scene_capture", property) > 0 && property[0] == '1') return true;
#endif
    std::istringstream lines(profile);
    std::string line;
    bool on = false;
    while (std::getline(lines, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.compare(0, 23, "VIRTUAL_FRAMEGEN_SCENE=") == 0) on = line.compare(23, std::string::npos, "true") == 0;
    }
    return on;
}
void configure(bool on) { gEnabled = on; }
bool enabled() { return gEnabled.load(std::memory_order_relaxed); }

}  // namespace robian::scene_capture
