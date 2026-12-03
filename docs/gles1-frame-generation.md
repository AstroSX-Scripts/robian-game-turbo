# OpenGL ES 1 frame generation

On compatible drivers, the direct renderer captures the game window through an EGLImage backed by an Android hardware buffer. It processes the copy on the existing independent OpenGL ES 3 worker. The game keeps its original GL context.

When a GLES 1 driver rejects EGLImage import or the framebuffer-to-image copy, the same renderer reads the default framebuffer as RGBA and uploads it to a regular GLES 3 texture. The fallback uses two reusable CPU staging buffers, never waits for a staging slot, and is not used for GLES 2 or GLES 3. The readback itself is synchronous and can be slower than direct capture. If capture still fails, the game keeps its original presentation.

For device validation, run the GLES 1 case in `FrameGenerationPlaybackTest`, then try Exploration Lite at x2. If the driver switches paths, look for `GLES 1 framebuffer readback uploaded` and nonzero `syntheticDisplayedFPS` for that pipeline. Compare native FPS with frame generation turned off. Motion Blur is not enabled on GLES 1.

