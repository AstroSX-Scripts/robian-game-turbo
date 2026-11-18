#pragma once
namespace rtx::fg { struct State; }
namespace rtx::nullfg {
bool initialize(fg::State &state);
void prepare(fg::State &state);
void motion(fg::State &state);
void generate(fg::State &state);
}
