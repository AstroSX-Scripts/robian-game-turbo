// The frame rate graph under the counters
package com.yassernull.robiangameturbo.services.overlay

import android.content.Context
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.Paint
import android.graphics.Path
import android.view.View
import kotlin.math.max

/** The game's frames a second over the last [CounterGraph.SAMPLES] readings, newest on the right. */
internal class CounterGraph(context: Context) : View(context) {
    private val density = resources.displayMetrics.density
    private val line = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        style = Paint.Style.STROKE
        strokeWidth = 1.5f * density
        color = Color.WHITE
        strokeJoin = Paint.Join.ROUND
    }
    private val guide = Paint().apply {
        strokeWidth = density
        color = Color.argb(70, 255, 255, 255)
    }
    private val path = Path()
    private var samples: List<Int> = emptyList()

    fun show(samples: List<Int>) {
        if (samples == this.samples) return
        this.samples = samples
        invalidate()
    }

    override fun onMeasure(widthMeasureSpec: Int, heightMeasureSpec: Int) {
        setMeasuredDimension(resolveSize((WIDTH_DP * density).toInt(), widthMeasureSpec), resolveSize((HEIGHT_DP * density).toInt(), heightMeasureSpec))
    }

    override fun onDraw(canvas: Canvas) {
        val w = width.toFloat()
        val h = height.toFloat()
        canvas.drawLine(0f, h - guide.strokeWidth / 2, w, h - guide.strokeWidth / 2, guide)
        if (samples.size < 2) return
        // Scaled to the highest reading, at least 60.
        val top = max(samples.max(), 60).toFloat()
        val step = w / (SAMPLES - 1)
        val start = w - step * (samples.size - 1)
        path.reset()
        samples.forEachIndexed { index, value ->
            val x = start + step * index
            val y = h - line.strokeWidth - (h - 2 * line.strokeWidth) * value / top
            if (index == 0) path.moveTo(x, y) else path.lineTo(x, y)
        }
        canvas.drawPath(path, line)
    }

    companion object {
        const val SAMPLES = 60
        private const val WIDTH_DP = 120
        private const val HEIGHT_DP = 32
    }
}
