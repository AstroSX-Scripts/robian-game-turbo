package com.yassernull.rootgameturbo.core

/**
 * Spatial upscalers for virtual apps, stored as VIRTUAL_UPSCALER.
 *
 * With a reduced SCREEN_RESOLUTION the game renders fewer pixels. Off leaves the
 * enlargement to the system compositor (bilinear). The others keep the window at
 * full size and upscale the reduced image in the guest's OpenGL ES 3 swap or
 * Vulkan present.
 */
object Upscaler {
    const val KEY = "VIRTUAL_UPSCALER"
    const val OFF = "Off"
    const val SGSR = "SGSR"
    const val SGSR_QUALITY = "SGSR Quality"
    const val NEAREST = "Nearest"

    val options = listOf(OFF, SGSR, SGSR_QUALITY, NEAREST)

    /** Native mode passed to NativeCore.setVirtualUpscaler. */
    fun mode(value: String?): Int = when (value?.trim()) {
        SGSR -> 1
        SGSR_QUALITY -> 2
        NEAREST -> 3
        else -> 0
    }

    fun description(value: String?): String = when (mode(value)) {
        1 -> "Snapdragon GSR: edge-aware upscale with sharpening"
        2 -> "Snapdragon GSR with edge direction: sharper edges, slightly slower"
        3 -> "Hard pixels, for pixel-art games"
        else -> "The system stretches the lower resolution (bilinear)"
    }
}
