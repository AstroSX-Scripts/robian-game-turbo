#pragma once
#include "../rgt_target.h"
#include <dobby.h>

namespace rgt::engine {
// Inline-hooks |target|, storing the trampoline to the original in |*original|.
// Returns 0 on success. Hides the one place where the two Dobby builds differ.
inline int hookFunction(void* target, void* replacement, void** original) {
#if RGT_DOBBY_TYPED_HOOK
    return DobbyHook(target, reinterpret_cast<dobby_dummy_func_t>(replacement),
                     reinterpret_cast<dobby_dummy_func_t*>(original));
#else
    return DobbyHook(target, replacement, original);
#endif
}
}  // namespace rgt::engine
