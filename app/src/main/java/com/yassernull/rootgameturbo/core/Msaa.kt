package com.yassernull.rootgameturbo.core

/**
 * MSAA limit for virtual apps, stored as VIRTUAL_MSAA and read when the game
 * starts. It only lowers the game's own multisampling (OpenGL ES and Vulkan): Default
 * keeps it, 1x turns it off, 2x and 4x cap it.
 */
object Msaa {
    const val KEY = "VIRTUAL_MSAA"
    const val DEFAULT = "Default"

    val options = listOf(DEFAULT, "1x", "2x", "4x")

    /** Most samples, as passed to NativeCore.setVirtualMsaa; 0 keeps the game's. */
    fun samples(value: String?): Int = when (value?.trim()) {
        "1x" -> 1
        "2x" -> 2
        "4x" -> 4
        else -> 0
    }

    fun option(value: String?): String = options.firstOrNull { samples(it) == samples(value) } ?: DEFAULT

    fun description(value: String?): String = when (samples(value)) {
        1 -> "Multisampling off: faster, jagged edges"
        2 -> "At most 2x multisampling"
        4 -> "At most 4x multisampling"
        else -> "The game's own anti-aliasing"
    }
}
