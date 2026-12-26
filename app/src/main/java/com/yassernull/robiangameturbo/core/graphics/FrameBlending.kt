package com.yassernull.robiangameturbo.core.graphics

/**
 * Frame blending for virtual apps: frames that arrive faster than the screen
 * refreshes are merged into the frame it shows, like a camera shutter, so
 * the extra frames are not thrown away. It blends to the Screen FPS setting
 * (or the panel's highest refresh when that is Max). With frame generation
 * on, it blends the generator's output; the generation level is never
 * changed.
 *
 * - VIRTUAL_FRAME_BLENDING: true or false.
 * - VIRTUAL_FRAME_BLENDING_SHUTTER: 10..100, the shutter as a share of one
 *   refresh. 100 merges every frame of a refresh evenly; less favors the
 *   newest frames, for less trailing.
 */
object FrameBlending {
    const val KEY = "VIRTUAL_FRAME_BLENDING"
    const val SHUTTER_KEY = "VIRTUAL_FRAME_BLENDING_SHUTTER"

    const val MIN_SHUTTER = 10
    const val DEFAULT_SHUTTER = 100

    fun enabled(value: String?): Boolean = value?.trim().toBoolean()

    fun shutter(value: String?): Int {
        val number = value?.trim()?.toFloatOrNull()?.takeIf { it.isFinite() } ?: return DEFAULT_SHUTTER
        return number.coerceIn(MIN_SHUTTER.toFloat(), 100f).toInt()
    }
}
