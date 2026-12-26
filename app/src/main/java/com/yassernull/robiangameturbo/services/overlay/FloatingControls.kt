// The floating icon, the in-game menu and the counters over a game: the app's own and, the same
// ones, those of a patched game (embed/EmbeddedMenu)
package com.yassernull.robiangameturbo.services.overlay

import android.animation.ValueAnimator
import android.app.Dialog
import android.content.Context
import android.content.ContextWrapper
import android.graphics.Color
import android.graphics.ColorMatrix
import android.graphics.ColorMatrixColorFilter
import android.graphics.PixelFormat
import android.graphics.drawable.GradientDrawable
import android.os.Build
import android.os.Handler
import android.os.Looper
import android.view.Choreographer
import android.view.Gravity
import android.view.MotionEvent
import android.view.View
import android.view.Window
import android.view.WindowManager
import android.view.animation.DecelerateInterpolator
import android.widget.ImageView
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import androidx.compose.ui.platform.ComposeView
import androidx.lifecycle.setViewTreeLifecycleOwner
import androidx.savedstate.setViewTreeSavedStateRegistryOwner
import com.yassernull.robiangameturbo.R
import com.yassernull.robiangameturbo.core.files.GameFiles
import com.yassernull.robiangameturbo.core.managers.CpuTuning
import com.yassernull.robiangameturbo.core.managers.DeviceStats
import com.yassernull.robiangameturbo.core.managers.DeviceStatsReader
import com.yassernull.robiangameturbo.core.managers.readGpuName
import com.yassernull.robiangameturbo.core.preferences.readCpuInfo
import com.yassernull.robiangameturbo.core.preferences.writeCpuModelConfig
import com.yassernull.robiangameturbo.ui.components.FrameStats
import com.yassernull.robiangameturbo.ui.components.floatingCounterText
import com.yassernull.robiangameturbo.ui.menu.CHART_SAMPLES
import com.yassernull.robiangameturbo.ui.menu.GameMenuHost
import com.yassernull.robiangameturbo.ui.menu.MENU_BLUR_DP
import com.yassernull.robiangameturbo.ui.menu.MenuStyle
import com.yassernull.robiangameturbo.ui.menu.gameMenu
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext
import java.io.File
import java.util.concurrent.Executors
import java.util.concurrent.atomic.AtomicBoolean
import java.util.function.Consumer
import kotlin.math.abs

internal class FloatingControls(context: Context, private val owner: FloatingControlsOwner) : ContextWrapper(context) {
    private val window: WindowManager
    private var bubble: ImageView? = null
    private var bubbleAttached = false
    private var bubbleAnimator: ValueAnimator? = null
    private var panel: Dialog? = null
    private var panelLifecycleOwner: OverlayLifecycleOwner? = null
    private var panelBlurListener: Consumer<Boolean>? = null

    // While the menu's background blurs the game, the menu draws a frame at
    // every vsync. The system keeps a window that has not drawn for a moment
    // as a still picture, and the blur behind it then follows the game late.
    private var panelRedraw: Choreographer.FrameCallback? = null
    private val bubbleParams: WindowManager.LayoutParams
    private val panelParams: WindowManager.LayoutParams
    private val counter: CounterWindow
    private val handler = Handler(Looper.getMainLooper())
    private val profile = PendingConfig { configFile() }
    private val configWriter = Runnable { writePendingChanges() }

    // Root commands and the ping wait, so they stay off the main thread.
    private val background = Executors.newSingleThreadExecutor()
    private val statsReader by lazy { DeviceStatsReader(applicationContext, askRoot = !owner.patched) }
    private val statsReading = AtomicBoolean()
    private var statsReadAt = 0L
    private val menu by lazy { Menu() }

    // The graph's readings, one a second.
    private var frameRates = emptyList<Int>()
    private var graphSampledAt = 0L

    init {
        window = getSystemService(WINDOW_SERVICE) as WindowManager
        val type = owner.windowType
        // FLAG_LAYOUT_NO_LIMITS lets the docked icon sit half outside the screen.
        bubbleParams = WindowManager.LayoutParams(
            dp(BUBBLE_SIZE_DP),
            dp(BUBBLE_SIZE_DP),
            type,
            WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE or WindowManager.LayoutParams.FLAG_LAYOUT_IN_SCREEN or WindowManager.LayoutParams.FLAG_LAYOUT_NO_LIMITS,
            PixelFormat.TRANSLUCENT,
        ).apply {
            gravity = Gravity.TOP or Gravity.START
            val prefs = getSharedPreferences("virtual_overlay", 0)
            x = dockedX(right = prefs.getBoolean("docked_right", false))
            // The menu opens beside the icon and cannot be moved, so the icon stays at the top.
            y = dp(BUBBLE_TOP_DP)
        }
        bubble = ImageView(this).apply {
            setImageDrawable(getDrawable(R.mipmap.ic_launcher))
            scaleType = ImageView.ScaleType.CENTER_CROP
            background = GradientDrawable().apply {
                shape = GradientDrawable.OVAL
                setColor(Color.DKGRAY)
            }
            // The oval background is the outline, so the icon is clipped to a circle.
            clipToOutline = true
            elevation = dp(6).toFloat()
            setOnTouchListener(DragListener())
            setDocked(this, docked = true, animate = false)
        }
        panelParams = WindowManager.LayoutParams(dp(312), WindowManager.LayoutParams.WRAP_CONTENT, type, WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE or WindowManager.LayoutParams.FLAG_LAYOUT_IN_SCREEN, PixelFormat.TRANSLUCENT).apply {
            gravity = Gravity.TOP or Gravity.START
            x = bubbleParams.x + dp(60)
            y = bubbleParams.y
        }
        for (params in listOf(bubbleParams, panelParams)) {
            params.token = owner.windowToken
            // A game may turn this off for its own windows; the menu cannot be drawn without it.
            params.flags = params.flags or WindowManager.LayoutParams.FLAG_HARDWARE_ACCELERATED
        }
        counter = CounterWindow(this, window, type, owner.windowToken)
    }

    /** The game is still shown: its icon and its counters follow. */
    fun refresh(now: Long) {
        showBubble()
        syncCounters(now)
    }

    // The screen turned (a game can run in portrait): an open menu is resized to
    // fit and moved back on screen, and a docked icon stays on its edge of the new width.
    fun screenTurned() {
        if (panel != null) {
            sizePanelParams()
            updatePanelPosition()
            return
        }
        bubbleParams.x = dockedX(right = getSharedPreferences("virtual_overlay", 0).getBoolean("docked_right", false))
        bubble?.takeIf { bubbleAttached }?.let { runCatching { window.updateViewLayout(it, bubbleParams) } }
    }

    private fun showBubble() {
        val view = bubble ?: return
        if (bubbleAttached) return
        runCatching { window.addView(view, bubbleParams) }
            .onSuccess { bubbleAttached = true }
            .onFailure {
                android.util.Log.e(TAG, "Could not show the in-game floating icon", it)
                owner.failed()
            }
    }

    private fun syncCounters(now: Long) {
        val values = savedValues()
        // What the app's own settings screen changed shows in an open menu too.
        if (panel != null) menu.reload(values)
        val frameGeneration = values["VIRTUAL_FRAMEGEN_X2"].toBoolean()
        val items = OverlayItems.shown(values).filter { it != OverlayItem.GENERATED || frameGeneration }
        val menuOpen = panel != null
        if (menuOpen || items.any { !it.fromEngine }) readStats(now, withPing = menuOpen || OverlayItem.PING in items)
        val graph = OverlayItems.graph(values)
        if (menuOpen || graph || items.any { it.fromEngine }) menu.frames = readFrameReports(configFile())
        if (graph && now - graphSampledAt >= GRAPH_INTERVAL_MS) {
            graphSampledAt = now
            frameRates = (frameRates + menu.frames.native).takeLast(CounterGraph.SAMPLES)
        }
        if (items.isEmpty() && !graph) {
            counter.hide()
            return
        }
        counter.show(floatingCounterText(this, items, menu.frames, menu.stats, OverlayItems.colored(values)), OverlayItems.cornerDp(values), OverlayItems.blur(values), frameRates.takeIf { graph })
    }

    private fun readStats(now: Long, withPing: Boolean) {
        if (now - statsReadAt < STATS_INTERVAL_MS || !statsReading.compareAndSet(false, true)) return
        statsReadAt = now
        inBackground {
            val stats = runCatching { statsReader.read(withPing) }.getOrNull()
            handler.post {
                statsReading.set(false)
                if (stats != null) menu.show(stats)
            }
        }
    }

    // The game's CPU settings, or the phone's own when it asks for none.
    fun tuneCpu() {
        if (owner.patched) return
        val values = savedValues()
        inBackground { CpuTuning.apply(applicationContext, values) }
    }

    private fun inBackground(work: () -> Unit) {
        runCatching { background.execute(work) }
    }

    private inner class DragListener : View.OnTouchListener {
        private var downX = 0f
        private var downY = 0f
        private var startX = 0
        private var moved = false
        override fun onTouch(view: View, event: MotionEvent): Boolean {
            when (event.action) {
                MotionEvent.ACTION_DOWN -> {
                    bubbleAnimator?.cancel()
                    (view as? ImageView)?.let { setDocked(it, docked = false, animate = true) }
                    downX = event.rawX
                    downY = event.rawY
                    startX = bubbleParams.x
                    moved = false
                    return true
                }
                MotionEvent.ACTION_MOVE -> {
                    val dx = (event.rawX - downX).toInt()
                    val dy = (event.rawY - downY).toInt()
                    if (abs(dx) > dp(5) || abs(dy) > dp(5))moved = true
                    bubbleParams.x = (startX + dx).coerceIn(dockedX(right = false), dockedX(right = true))
                    window.updateViewLayout(view, bubbleParams)
                    updatePanelPosition()
                    return true
                }
                MotionEvent.ACTION_UP, MotionEvent.ACTION_CANCEL -> {
                    if (!moved && event.action == MotionEvent.ACTION_UP) {
                        togglePanel()
                    } else if (panel == null) {
                        dockBubble()
                    } else {
                        moveBubbleTo(onScreenX(nearestRight()))
                    }
                    return true
                }
            }
            return true
        }
    }

    private fun dismissPanel() {
        val dialog = panel ?: return
        releasePanel(dialog)
        dialog.dismiss()
    }

    private fun releasePanel(dialog: Dialog) {
        if (panel !== dialog) return
        panel = null
        menu.save(mapOf(FPS_REPORT_KEY to null))
        dockBubble()
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
            panelBlurListener?.let { window.removeCrossWindowBlurEnabledListener(it) }
        }
        panelBlurListener = null
        redrawPanel(null)
        panelLifecycleOwner?.destroy()
        panelLifecycleOwner = null
    }

    // Redraws [view] at every vsync until called again with null.
    private fun redrawPanel(view: View?) {
        panelRedraw?.let { Choreographer.getInstance().removeFrameCallback(it) }
        panelRedraw = view?.let {
            object : Choreographer.FrameCallback {
                override fun doFrame(frameTimeNanos: Long) {
                    view.invalidate()
                    Choreographer.getInstance().postFrameCallback(this)
                }
            }.also { Choreographer.getInstance().postFrameCallback(it) }
        }
    }

    private fun nearestRight(): Boolean = bubbleParams.x + dp(BUBBLE_SIZE_DP) / 2 > resources.displayMetrics.widthPixels / 2

    // Docked: half the icon is past the screen edge.
    private fun dockedX(right: Boolean): Int {
        val size = dp(BUBBLE_SIZE_DP)
        return if (right) resources.displayMetrics.widthPixels - size / 2 else -size / 2
    }

    // Fully on screen, touching the edge, while the menu is open.
    private fun onScreenX(right: Boolean): Int = if (right) (resources.displayMetrics.widthPixels - dp(BUBBLE_SIZE_DP)).coerceAtLeast(0) else 0

    // Slides the icon into the nearest side edge, half outside the screen, and fades it.
    private fun dockBubble() {
        val view = bubble ?: return
        val right = nearestRight()
        getSharedPreferences("virtual_overlay", 0).edit().putBoolean("docked_right", right).apply()
        moveBubbleTo(dockedX(right))
        setDocked(view, docked = true, animate = true)
    }

    private fun moveBubbleTo(targetX: Int) {
        val view = bubble ?: return
        bubbleAnimator?.cancel()
        bubbleAnimator = ValueAnimator.ofInt(bubbleParams.x, targetX).apply {
            duration = BUBBLE_SNAP_MS
            interpolator = DecelerateInterpolator()
            addUpdateListener { animation ->
                bubbleParams.x = animation.animatedValue as Int
                if (bubbleAttached) runCatching { window.updateViewLayout(view, bubbleParams) }
                updatePanelPosition()
            }
            start()
        }
    }

    // A docked icon is faded and a little see-through; touching it brings back its colors.
    private fun setDocked(view: ImageView, docked: Boolean, animate: Boolean) {
        view.colorFilter = if (docked) ColorMatrixColorFilter(ColorMatrix().apply { setSaturation(DOCKED_SATURATION) }) else null
        val alpha = if (docked) DOCKED_ALPHA else 1f
        if (animate) view.animate().alpha(alpha).setDuration(BUBBLE_SNAP_MS).start() else view.alpha = alpha
    }

    private fun updatePanelPosition() {
        val panelWindow = panel?.window ?: return
        positionPanelParams()
        applyPanelPosition(panelWindow)
    }

    private fun applyPanelPosition(panelWindow: Window) {
        panelWindow.attributes = panelWindow.attributes.apply {
            width = panelParams.width
            height = panelParams.height
            x = panelParams.x
            y = panelParams.y
        }
    }

    // As large as fits the screen, up to the menu's own size.
    private fun sizePanelParams() {
        val metrics = resources.displayMetrics
        panelParams.width = minOf(dp(PANEL_WIDTH_DP), metrics.widthPixels - dp(16)).coerceAtLeast(dp(180))
        panelParams.height = minOf(dp(PANEL_HEIGHT_DP), metrics.heightPixels - dp(24)).coerceAtLeast(dp(180))
    }

    private fun positionPanelParams() {
        val metrics = resources.displayMetrics
        val maxX = (metrics.widthPixels - panelParams.width).coerceAtLeast(0)
        val gap = dp(8)
        val rightX = bubbleParams.x + dp(BUBBLE_SIZE_DP) + gap
        panelParams.x = if (rightX + panelParams.width <= metrics.widthPixels) {
            rightX
        } else {
            bubbleParams.x - panelParams.width - gap
        }.coerceIn(0, maxX)
        val maxY = (metrics.heightPixels - panelParams.height - dp(8)).coerceAtLeast(dp(8))
        panelParams.y = bubbleParams.y.coerceIn(dp(8), maxY)
    }

    private fun togglePanel() {
        panel?.let {
            dismissPanel()
            return
        }
        bubble?.let { setDocked(it, docked = false, animate = true) }
        bubbleParams.x = onScreenX(nearestRight())
        bubble?.takeIf { bubbleAttached }?.let { runCatching { window.updateViewLayout(it, bubbleParams) } }
        val lifecycleOwner = OverlayLifecycleOwner()
        val blurred = mutableStateOf(false)
        menu.open()

        @Suppress("DEPRECATION")
        val panelContext = runCatching {
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R && owner.windowToken == null) {
                createDisplayContext(window.defaultDisplay).createWindowContext(panelParams.type, null)
            } else {
                this
            }
        }.getOrElse {
            lifecycleOwner.destroy()
            android.util.Log.e(TAG, "Could not create the in-game floating window context", it)
            return
        }
        val dialog = Dialog(panelContext, R.style.Theme_RobianGameTurbo_FloatingPanel)
        val panelWindow = dialog.window ?: run {
            lifecycleOwner.destroy()
            return
        }
        panelLifecycleOwner = lifecycleOwner
        val compose = ComposeView(owner.translated(panelContext)).apply {
            setViewTreeLifecycleOwner(lifecycleOwner)
            setViewTreeSavedStateRegistryOwner(lifecycleOwner)
            setContent { gameMenu(menu, menuStyle, blurred.value) }
        }
        sizePanelParams()
        positionPanelParams()
        dialog.setContentView(compose)
        dialog.setCanceledOnTouchOutside(false)
        dialog.setOnDismissListener { releasePanel(dialog) }
        panelWindow.setType(panelParams.type)
        panelWindow.setFormat(PixelFormat.TRANSLUCENT)
        panelWindow.addFlags(panelParams.flags)
        panelWindow.clearFlags(WindowManager.LayoutParams.FLAG_DIM_BEHIND)
        panelWindow.setGravity(panelParams.gravity)
        panelWindow.setBackgroundDrawable(
            GradientDrawable().apply {
                // Window backdrop blur follows this drawable's rounded bounds.
                setColor(Color.argb(1, 0, 0, 0))
                cornerRadius = dp(24).toFloat()
            },
        )
        panelWindow.attributes = panelWindow.attributes.apply { token = owner.windowToken }
        applyPanelPosition(panelWindow)
        panel = dialog
        runCatching { dialog.show() }
            .onSuccess {
                if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
                    val blurListener = Consumer<Boolean> { enabled ->
                        if (panel === dialog) {
                            panelWindow.setBackgroundBlurRadius(if (enabled) panelBlurRadius() else 0)
                            blurred.value = enabled
                            redrawPanel(if (enabled) panelWindow.decorView else null)
                        }
                    }
                    runCatching { window.addCrossWindowBlurEnabledListener(mainExecutor, blurListener) }
                        .onSuccess { panelBlurListener = blurListener }
                        .onFailure { android.util.Log.w(TAG, "Window backdrop blur is unavailable", it) }
                }
            }
            .onFailure {
                releasePanel(dialog)
                android.util.Log.e(TAG, "Could not show the in-game floating panel", it)
            }
    }

    private fun configFile(): File? = owner.game?.let { File(File(filesDir, "config"), it) }

    private fun savedValues(): Map<String, String> = profile.values()

    private fun writePendingChanges() {
        handler.removeCallbacks(configWriter)
        val written = profile.write()
        if (written.any { it in CpuTuning.KEYS }) tuneCpu()
    }

    private val menuStyle by lazy { MenuStyle(applicationContext) }

    /** What the menu shows and changes. */
    private inner class Menu : GameMenuHost {
        override var values by mutableStateOf(emptyMap<String, String>())
            private set
        override var frames by mutableStateOf(FrameStats())
        override var stats by mutableStateOf(DeviceStats())
            private set
        override var frameTimes by mutableStateOf(emptyList<Float>())
            private set
        override var temperatures by mutableStateOf(emptyList<Float>())
            private set
        override val deviceName: String = Build.MODEL
        override var gpuName by mutableStateOf("-")
            private set
        override var rooted by mutableStateOf(false)
            private set
        override val virtualMode: Boolean get() = owner.virtualMode
        override val patched: Boolean get() = owner.patched
        override val gameFiles: GameFiles? get() = runCatching { owner.gameFiles() }.getOrNull()

        fun open() {
            values = savedValues()
            frameTimes = emptyList()
            temperatures = emptyList()
            save(mapOf(FPS_REPORT_KEY to "true"))
            inBackground {
                val name = if (gpuName == "-") readGpuName() else null
                val root = !owner.patched && CpuTuning.hasRoot()
                handler.post {
                    if (name != null) gpuName = name
                    rooted = root
                }
            }
        }

        fun show(stats: DeviceStats) {
            this.stats = stats
            if (panel == null) return
            frames.frameMs?.let { frameTimes = (frameTimes + it.toFloat()).takeLast(CHART_SAMPLES) }
            stats.cpuTemperature?.let { temperatures = (temperatures + it.toFloat()).takeLast(CHART_SAMPLES) }
        }

        // Written a moment later: a slider sends many values while it is dragged.
        fun reload(saved: Map<String, String>) {
            if (saved != values) values = saved
        }

        override fun save(changes: Map<String, String?>) {
            profile.change(changes)
            values = values applying changes
            handler.removeCallbacks(configWriter)
            handler.postDelayed(configWriter, CONFIG_DEBOUNCE_MS)
        }

        override fun saveCpuModel(socModel: String?, socManufacturer: String?, cpuInfo: String) {
            writePendingChanges()
            val game = configFile()?.name ?: return
            writeCpuModelConfig(this@FloatingControls, game, values["ENABLED"].toBoolean(), socModel, socManufacturer, cpuInfo)
            values = savedValues()
        }

        override fun cpuInfo(): String = configFile()?.let { readCpuInfo(this@FloatingControls, it.name) }.orEmpty()

        override fun reset() {
            saveCpuModel(null, null, "")
            save(values.keys.filter { it != "ENABLED" && it != FPS_REPORT_KEY }.associateWith { null })
        }

        override suspend fun sessionLog(): String = withContext(Dispatchers.IO) { owner.sessionLog() }

        override fun setTyping(typing: Boolean) {
            val panelWindow = panel?.window ?: return
            if (typing) {
                panelWindow.clearFlags(WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE)
            } else {
                panelWindow.addFlags(WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE)
            }
        }

        override fun close() = dismissPanel()
    }

    private fun dp(value: Int) = (value * resources.displayMetrics.density).toInt()
    private fun panelBlurRadius() = dp(MENU_BLUR_DP)

    /**
     * The game went behind another app but still runs: the icon, the menu and the
     * counters go until [refresh] shows them again, and the CPU gets its own
     * settings back until [tuneCpu].
     */
    fun hide() {
        panel?.let { dismissPanel() }
        writePendingChanges()
        if (!owner.patched) inBackground { CpuTuning.restore(applicationContext) }
        counter.hide()
        bubbleAnimator?.cancel()
        if (bubbleAttached) bubble?.let { runCatching { window.removeView(it) } }
        bubbleAttached = false
    }

    fun close() {
        panel?.let { dismissPanel() }
        writePendingChanges()
        // Last in the queue, after any settings still being applied.
        if (!owner.patched) inBackground { CpuTuning.restore(applicationContext) }
        background.shutdown()
        counter.hide()
        bubbleAnimator?.cancel()
        if (bubbleAttached) bubble?.let { runCatching { window.removeView(it) } }
        bubbleAttached = false
    }

    private companion object {
        const val TAG = "FloatingControls"
        const val PANEL_WIDTH_DP = 420
        const val PANEL_HEIGHT_DP = 360
        const val STATS_INTERVAL_MS = 1_000L
        const val GRAPH_INTERVAL_MS = 1_000L
        const val BUBBLE_SIZE_DP = 48
        const val BUBBLE_TOP_DP = 8
        const val BUBBLE_SNAP_MS = 220L
        const val DOCKED_ALPHA = .8f

        // How much color a docked icon keeps: 0 is fully gray, 1 is full color.
        const val DOCKED_SATURATION = .5f
        const val CONFIG_DEBOUNCE_MS = 100L

        // The engine publishes its figures while this is on, with or without a counter.
        const val FPS_REPORT_KEY = "VIRTUAL_FPS_REPORT"
    }
}
