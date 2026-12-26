/*
* Color wheel control: picks hue and saturation at a set brightness.
*/
package com.yassernull.robiangameturbo.ui.components

import android.content.Context
import android.graphics.Bitmap
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.Paint
import android.view.MotionEvent
import android.view.View
import kotlin.math.atan2
import kotlin.math.cos
import kotlin.math.min
import kotlin.math.sin
import kotlin.math.sqrt

class ColorWheelView(
    context: Context,
    initialColor: Int,
    initialBrightness: Float,
    private val onColorChanged: (Int) -> Unit,
) : View(context) {
    private val bitmapPaint = Paint(Paint.ANTI_ALIAS_FLAG)
    private val selectorPaint =
        Paint(Paint.ANTI_ALIAS_FLAG).apply {
            style = Paint.Style.STROKE
            strokeWidth = 4f
            color = Color.WHITE
        }
    private val selectorShadowPaint =
        Paint(Paint.ANTI_ALIAS_FLAG).apply {
            style = Paint.Style.STROKE
            strokeWidth = 7f
            color = Color.BLACK
        }
    private var wheelBitmap: Bitmap? = null
    private var wheelSize = 0
    private var hue = 0f
    private var saturation = 1f
    private var brightness = initialBrightness

    init {
        setColor(initialColor)
    }

    fun setColor(color: Int) {
        val hsv = FloatArray(3)
        Color.colorToHSV(color, hsv)
        hue = hsv[0]
        saturation = hsv[1]
        invalidate()
    }

    fun setBrightness(value: Float) {
        brightness = value.coerceIn(0f, 1f)
        invalidate()
    }

    override fun onSizeChanged(
        w: Int,
        h: Int,
        oldw: Int,
        oldh: Int,
    ) {
        super.onSizeChanged(w, h, oldw, oldh)
        wheelSize = min(w, h)
        wheelBitmap = if (wheelSize > 0) createColorWheelBitmap(wheelSize) else null
    }

    override fun onDraw(canvas: Canvas) {
        super.onDraw(canvas)
        val bitmap = wheelBitmap ?: return
        val left = (width - wheelSize) / 2f
        val top = (height - wheelSize) / 2f
        canvas.drawBitmap(bitmap, left, top, bitmapPaint)

        val radius = wheelSize / 2f
        val angle = Math.toRadians(hue.toDouble())
        val selectorRadius = saturation * radius
        val x = left + radius + cos(angle).toFloat() * selectorRadius
        val y = top + radius + sin(angle).toFloat() * selectorRadius
        canvas.drawCircle(x, y, 11f, selectorShadowPaint)
        canvas.drawCircle(x, y, 11f, selectorPaint)
    }

    override fun onTouchEvent(event: MotionEvent): Boolean {
        // A list around the wheel must not scroll while a color is dragged.
        if (event.action == MotionEvent.ACTION_DOWN) parent?.requestDisallowInterceptTouchEvent(true)
        if (event.action != MotionEvent.ACTION_DOWN &&
            event.action != MotionEvent.ACTION_MOVE
        ) {
            return true
        }

        val radius = wheelSize / 2f
        if (radius <= 0f) return true
        val left = (width - wheelSize) / 2f
        val top = (height - wheelSize) / 2f
        val dx = event.x - (left + radius)
        val dy = event.y - (top + radius)
        val distance = sqrt(dx * dx + dy * dy)
        if (distance > radius) return true

        val angle = Math.toDegrees(atan2(dy, dx).toDouble()).toFloat()
        hue = if (angle < 0f) angle + 360f else angle
        saturation = (distance / radius).coerceIn(0f, 1f)
        onColorChanged(Color.HSVToColor(floatArrayOf(hue, saturation, brightness)))
        invalidate()
        return true
    }

    private fun createColorWheelBitmap(size: Int): Bitmap {
        val bitmap = Bitmap.createBitmap(size, size, Bitmap.Config.ARGB_8888)
        val radius = size / 2f
        val pixels = IntArray(size * size)
        for (y in 0 until size) {
            for (x in 0 until size) {
                val dx = x - radius
                val dy = y - radius
                val distance = sqrt(dx * dx + dy * dy)
                pixels[y * size + x] =
                    if (distance <= radius) {
                        val angle = Math.toDegrees(atan2(dy, dx).toDouble()).toFloat()
                        val pixelHue = if (angle < 0f) angle + 360f else angle
                        val pixelSaturation = (distance / radius).coerceIn(0f, 1f)
                        Color.HSVToColor(floatArrayOf(pixelHue, pixelSaturation, 1f))
                    } else {
                        Color.TRANSPARENT
                    }
            }
        }
        bitmap.setPixels(pixels, 0, size, 0, 0, size, size)
        return bitmap
    }
}
