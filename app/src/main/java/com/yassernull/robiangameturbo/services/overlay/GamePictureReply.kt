// The still picture behind the menu: the game's answer (GamePicture.java), its blur, and when to open
package com.yassernull.robiangameturbo.services.overlay

import java.nio.ByteBuffer

internal fun gamePictureName(game: String) = "$game.picture.0"

private const val HEADER = 7

/** ARGB pixels, rows from the top. */
internal class Pixels(val width: Int, val height: Int, val argb: IntArray)

/** [part] is what [picture] covers of the game's window: left, top, width and height in thousandths. */
internal class GamePictureReply(val number: Int, val picture: Pixels?, val part: IntArray)

/** Null for a damaged answer; no picture when the game could not take one. */
internal fun readGamePicture(bytes: ByteArray): GamePictureReply? {
    if (bytes.size < HEADER * 4) return null
    val input = ByteBuffer.wrap(bytes)
    val number = input.int
    val width = input.int
    val height = input.int
    val part = IntArray(4) { input.int }
    if (width !in 0..1024 || height !in 0..1024 || bytes.size != 4 * (HEADER + width * height)) return null
    if (width == 0 || height == 0 || part[2] <= 0 || part[3] <= 0) return GamePictureReply(number, null, part)
    // A see-through window gives see-through pixels; the background is solid.
    val argb = IntArray(width * height) { input.int or (0xff shl 24) }
    return GamePictureReply(number, Pixels(width, height, argb), part)
}

/** Three box blurs, close to a Gaussian one. */
internal fun blurred(source: Pixels, radius: Int): Pixels {
    val width = source.width
    val height = source.height
    var from = source.argb.copyOf()
    var into = IntArray(from.size)
    repeat(3) {
        blurLines(from, into, width, height, 1, width, radius)
        blurLines(into, from, height, width, width, 1, radius)
    }
    into = from
    return Pixels(width, height, into)
}

// Each of [lines] lines of [length] pixels, [step] apart, averaged over 2 * radius + 1 of them.
private fun blurLines(from: IntArray, into: IntArray, length: Int, lines: Int, step: Int, next: Int, radius: Int) {
    val window = 2 * radius + 1
    for (line in 0 until lines) {
        val start = line * next
        var red = 0
        var green = 0
        var blue = 0
        fun add(at: Int, times: Int) {
            val color = from[start + at.coerceIn(0, length - 1) * step]
            red += (color shr 16 and 0xff) * times
            green += (color shr 8 and 0xff) * times
            blue += (color and 0xff) * times
        }
        for (i in -radius..radius) add(i, 1)
        for (i in 0 until length) {
            into[start + i * step] = (0xff shl 24) or (red / window shl 16) or (green / window shl 8) or (blue / window)
            add(i + radius + 1, 1)
            add(i - radius, -1)
        }
    }
}

/**
 * What of the picture lies under a rectangle given as fractions of the game's window. The edge
 * of the picture stands for what it does not cover.
 */
internal fun GamePictureReply.under(left: Float, top: Float, right: Float, bottom: Float): Pixels? {
    val source = picture ?: return null
    fun column(x: Float) = ((x * 1000 - part[0]) / part[2] * source.width).toInt()
    fun row(y: Float) = ((y * 1000 - part[1]) / part[3] * source.height).toInt()
    val x = column(left).coerceIn(0, source.width - 1)
    val y = row(top).coerceIn(0, source.height - 1)
    val width = column(right).coerceIn(x + 1, source.width) - x
    val height = row(bottom).coerceIn(y + 1, source.height) - y
    return Pixels(width, height, IntArray(width * height) { source.argb[(y + it / width) * source.width + x + it % width] })
}

/**
 * Opens the menu once: with the picture asked for when it is there, without one after the time
 * limit. A picture that comes later is not used, so an open menu's background never changes.
 */
internal class PictureWait<T : Any>(private val open: (T?) -> Unit) {
    private var number = 0
    private var picture: T? = null
    private var answered = false

    /** Tapped, and the picture is not there yet. */
    var opening = false
        private set

    fun asked(number: Int) {
        cancel()
        this.number = number
    }

    /** The icon was tapped; true when the caller has to call [timedOut] after the limit. */
    fun tapped(): Boolean {
        if (number == 0 || answered) {
            finish()
            return false
        }
        opening = true
        return true
    }

    fun arrived(number: Int, picture: T?) {
        if (number != this.number || number == 0) return
        this.picture = picture
        answered = true
        if (opening) finish()
    }

    fun timedOut() {
        if (opening) finish()
    }

    fun cancel() {
        number = 0
        picture = null
        answered = false
        opening = false
    }

    private fun finish() {
        val found = picture
        cancel()
        open(found)
    }
}
