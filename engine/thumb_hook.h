#pragma once
// Hooks 32-bit functions too short for Dobby's patch

namespace robian::engine {

#if defined(__arm__)
// Dobby writes 8 or 10 bytes. Android's 32-bit libraries have exported functions
// of 4 to 10 bytes side by side (AMotionEvent_getX, vkCreateDevice): its patch
// ran into the next one, and the game crashed there.
//
// True for a Thumb function that ends within those bytes: it must not go to Dobby.
bool thumbFunctionIsTiny(void* target);
// Hooks one with a 4-byte branch, storing a copy of it in |*original|. Returns 0
// on success; otherwise nothing is changed.
int hookTinyThumbFunction(void* target, void* replacement, void** original);
#endif

}  // namespace robian::engine
