#pragma once
namespace game_module::host {
// Starts the shared graphics engine for this process from its profile: GPU
// identity, reduced resolution, frame caps, upscaler, motion blur and Frame
// Generation. Does nothing the engine would not do in the virtual environment.
void startEngine();
// Whether the profile needs the real display (Frame Generation paces to it).
bool wantsDisplayInfo();
}  // namespace game_module::host
