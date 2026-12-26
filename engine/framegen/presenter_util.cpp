// Constants and EGL helpers shared by the presenter thread of frame generation (Session, in presenter.cpp and the files
// next to it).
#include "presenter_util.h"

namespace framegen::presenter_util {
bool hasExtension(const char* list, const char* name) {
    if (!list || !name) return false;
    const size_t length = std::strlen(name);
    for (const char* at = list; (at = std::strstr(at, name)) != nullptr; at += length) {
        const bool left = at == list || at[-1] == ' ';
        const bool right = at[length] == '\0' || at[length] == ' ';
        if (left && right) return true;
    }
    return false;
}
}  // namespace framegen::presenter_util
