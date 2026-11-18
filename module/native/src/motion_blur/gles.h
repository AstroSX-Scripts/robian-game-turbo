#pragma once
namespace rtx::lsfg::gles { struct State; }
namespace rtx::blur {
struct Gles;
bool availableGles(const lsfg::gles::State &state);
void drawGles(lsfg::gles::State &state);
void releaseGles(lsfg::gles::State &state, bool bound);
}
