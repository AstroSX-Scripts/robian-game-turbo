// The counters over a game, in a small window that can be dragged and remembers where it was left
package com.yassernull.robiangameturbo.overlay

import android.content.Context
import android.content.ContextWrapper
import android.graphics.Color
import android.graphics.PixelFormat
import android.graphics.drawable.GradientDrawable
import android.graphics.Typeface
import android.os.IBinder
import android.util.TypedValue
import android.view.Gravity
import android.view.MotionEvent
import android.view.View
import android.view.WindowManager
import android.widget.LinearLayout
import android.widget.TextView

/** A window of [type] for the counter text, attached to [windowToken]. */
internal class CounterWindow(context: Context, private val window: WindowManager, type: Int, windowToken: IBinder?) : ContextWrapper(context) {
    private val params = WindowManager.LayoutParams(WindowManager.LayoutParams.WRAP_CONTENT, WindowManager.LayoutParams.WRAP_CONTENT, type, WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE or WindowManager.LayoutParams.FLAG_LAYOUT_IN_SCREEN, PixelFormat.TRANSLUCENT).apply {
        gravity = Gravity.TOP or Gravity.START
        x = getSharedPreferences("virtual_fps_overlay", 0).getInt("x", dp(12))
        y = getSharedPreferences("virtual_fps_overlay", 0).getInt("y", dp(155))
        token = windowToken
        // A game may turn this off for its own windows; the counter cannot be drawn without it.
        flags = flags or WindowManager.LayoutParams.FLAG_HARDWARE_ACCELERATED
    }
    private val label = TextView(this).apply {
        setTextSize(TypedValue.COMPLEX_UNIT_SP, 14f)
        setTypeface(Typeface.DEFAULT, Typeface.BOLD)
        setTextColor(Color.WHITE)
    }
    private val graph = CounterGraph(this).apply { setPadding(0, dp(4), 0, 0) }
    private val content = LinearLayout(this).apply {
        orientation = LinearLayout.VERTICAL
        setPadding(dp(12), dp(8), dp(12), dp(8))
        background = GradientDrawable().apply { setColor(Color.argb(156, 60, 60, 60)) }
        addView(label)
        addView(graph, LinearLayout.LayoutParams(LinearLayout.LayoutParams.WRAP_CONTENT, LinearLayout.LayoutParams.WRAP_CONTENT).apply { topMargin = dp(4) })
        setOnTouchListener(DragListener())
    }
    private var attached = false
    private var shownGraph = View.GONE

    /** Shows [text], kept on screen, with corners [cornerDp] round and, unless null, a graph of [frameRates]. */
    fun show(text: String, cornerDp: Int, frameRates: List<Int>?) {
        (content.background as GradientDrawable).cornerRadius = dp(cornerDp).toFloat()
        graph.visibility = if (frameRates == null) View.GONE else View.VISIBLE
        frameRates?.let(graph::show)
        if (label.text.toString() == text && graph.visibility == shownGraph && attached) return
        label.text = text
        label.visibility = if (text.isEmpty()) View.GONE else View.VISIBLE
        shownGraph = graph.visibility
        content.measure(
            View.MeasureSpec.makeMeasureSpec(resources.displayMetrics.widthPixels, View.MeasureSpec.AT_MOST),
            View.MeasureSpec.makeMeasureSpec(resources.displayMetrics.heightPixels, View.MeasureSpec.AT_MOST),
        )
        val x = params.x.coerceIn(0, (resources.displayMetrics.widthPixels - content.measuredWidth).coerceAtLeast(0))
        val y = params.y.coerceIn(0, (resources.displayMetrics.heightPixels - content.measuredHeight).coerceAtLeast(0))
        if (x != params.x || y != params.y) {
            params.x = x
            params.y = y
            if (attached) window.updateViewLayout(content, params)
        }
        if (!attached) {
            runCatching { window.addView(content, params) }
                .onSuccess { attached = true }
                .onFailure { android.util.Log.e(TAG, "Could not show the FPS counter", it) }
        }
    }

    fun hide() {
        if (attached) runCatching { window.removeView(content) }
        attached = false
    }

    private inner class DragListener : View.OnTouchListener {
        private var downX = 0f
        private var downY = 0f
        private var startX = 0
        private var startY = 0
        override fun onTouch(view: View, event: MotionEvent): Boolean {
            when (event.action) {
                MotionEvent.ACTION_DOWN -> {
                    downX = event.rawX
                    downY = event.rawY
                    startX = params.x
                    startY = params.y
                    return true
                }
                MotionEvent.ACTION_MOVE -> {
                    val width = view.width.takeIf { it > 0 } ?: dp(150)
                    val height = view.height.takeIf { it > 0 } ?: dp(40)
                    params.x = (startX + (event.rawX - downX).toInt()).coerceIn(0, (resources.displayMetrics.widthPixels - width).coerceAtLeast(0))
                    params.y = (startY + (event.rawY - downY).toInt()).coerceIn(0, (resources.displayMetrics.heightPixels - height).coerceAtLeast(0))
                    window.updateViewLayout(view, params)
                    return true
                }
                MotionEvent.ACTION_UP -> {
                    getSharedPreferences("virtual_fps_overlay", 0).edit().putInt("x", params.x).putInt("y", params.y).apply()
                    return true
                }
            }
            return true
        }
    }

    private fun dp(value: Int) = (value * resources.displayMetrics.density).toInt()

    private companion object {
        const val TAG = "CounterWindow"
    }
}
