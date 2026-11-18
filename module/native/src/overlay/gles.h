#pragma once
namespace rtx::lsfg::gles { struct State; }
namespace rtx::overlay {
struct Gles;
void drawGles(lsfg::gles::State &state);
void releaseGles(lsfg::gles::State &state, bool bound);
}
