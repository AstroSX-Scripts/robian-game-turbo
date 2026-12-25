#pragma once
// GLSL sources for frame generation. Each compute source is prefixed with
// "#version 310 es" and its defines at compile time (see interpolator.cpp).
//
// Conventions shared by every pass:
//  * Internal textures store the image top row first (row 0 = top), which is
//    how AHardwareBuffer memory is laid out for both GLES and Vulkan games.
//    Only the passes that draw to the window flip Y.
//  * L0 is the half-resolution luma level. Flow at level l is per 8x8 block
//    of that level, in level-l pixels: xy = motion, z = mean absolute
//    difference of the best match (0..255 scale).
//  * Forward flow maps a block of the previous frame to the current frame,
//    backward flow maps a block of the current frame to the previous frame.
//  * Interpolated motion v always points from the previous to the current
//    frame (full-resolution pixels): pixel x at phase t samples previous at
//    x - t*v and current at x + (1-t)*v.

#include "shaders/present.h"
#include "shaders/pyramid.h"
#include "shaders/camera.h"
#include "shaders/flow.h"
#include "shaders/occlusion.h"
#include "shaders/compose.h"
