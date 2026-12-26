package com.yassernull.robiangameturbo.core.graphics

import com.yassernull.robiangameturbo.R

/**
 * MSAA limit for virtual apps, stored as VIRTUAL_MSAA and read when the game
 * starts. It only lowers the game's own multisampling (OpenGL ES and Vulkan): Default
 * keeps it, 1x turns it off, 2x and 4x cap it.
 */
object Msaa {
    const val KEY = "VIRTUAL_MSAA"
    const val DEFAULT = "Default"

    val options = listOf(DEFAULT, "1x", "2x", "4x")

    /** Most samples, as the engine reads them from the profile; 0 keeps the game's. */
    fun samples(value: String?): Int = when (value?.trim()) {
        "1x" -> 1
        "2x" -> 2
        "4x" -> 4
        else -> 0
    }

    fun option(value: String?): String = options.firstOrNull { samples(it) == samples(value) } ?: DEFAULT

    fun descriptionRes(value: String?): Int = when (samples(value)) {
        1 -> R.string.msaa_off_note
        2 -> R.string.msaa_2x_note
        4 -> R.string.msaa_4x_note
        else -> R.string.msaa_default_note
    }
}
