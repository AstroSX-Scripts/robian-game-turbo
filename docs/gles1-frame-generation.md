# OpenGL ES 1 frame generation

The direct renderer can capture an OpenGL ES 1 window through an EGLImage backed by an Android hardware buffer, and process the copies on the existing independent OpenGL ES 3 worker. The producer keeps its original GL context. Drivers need EGLImage texture import, hardware buffers, and native fences. If those are unavailable, the game keeps its original presentation.

This is for frame generation. Motion Blur still requires the GLES 3 in-game path on OpenGL and is not enabled by this change.

Device validation: run `FrameGenerationPlaybackTest#gles1SourceUsesIsolatedCaptureAndDisplaysGeneratedFrames`, then try Exploration Lite at x2 and look for `GLES 1 source using isolated EGLImage capture` and nonzero `syntheticDisplayedFPS` from the same pipeline. No Exploration Lite device result is claimed.
