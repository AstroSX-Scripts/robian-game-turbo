# Motion-compensated frame generation

Virtual mode now defaults to motion interpolation for profiles that do not explicitly
set the blending option. Existing explicit preferences remain unchanged. Disable
Frame Blending for a previously saved profile to use the new path.

Vulkan and GLES estimate previous-to-current and current-to-previous block flow,
including subpixel refinement, then inverse-warp at each intermediate phase.
Stationary patches are valid matches. Inconsistent flow, out-of-bounds samples,
and photometric disagreement select a reliable endpoint instead of blindly
cross-fading two images. This is a coarse-to-fine block search, not a neural
model or a full image pyramid. It cannot guarantee recovery of hidden content,
HUD separation, or motion vectors from game engines. Vulkan still shares its
existing history-resolution and presentation limitations.

Gradle generates both Vulkan SPIR-V headers from source using the NDK glslc.
For a native build on Termux, set RGT_GLSLC to the executable path if needed.
Direct ndk-build users must generate both headers (see build_shaders.py) or pass
RGT_FRAMEGEN_SHADER_DIR pointing to a directory containing them.

Validation checklist: compare x2 and x4 with blending off; pan a textured scene,
move across a foreground/background boundary, test stationary UI and scene cuts,
and compare sourceFPS, generatedSubmitFPS, timedGeneratedFPS and GPU cost on
real hardware. A successful submission alone does not prove a visible frame.

## Conservative warp validation

Both flow directions must agree at their corresponding endpoints, have low
matching error, and pass inverse-warp convergence and photometric checks.
Displacements above 48 output pixels and unverified or occluded regions use
an unwarped real endpoint. This deliberately prioritizes avoiding geometric
distortion over interpolating every pixel; rejected areas can still judder.
