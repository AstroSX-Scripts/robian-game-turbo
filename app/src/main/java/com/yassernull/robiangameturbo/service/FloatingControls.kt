// The floating icon, the in-game menu and the counters over a game: the app's own and, the same
// ones, those of a patched game (embed/EmbeddedMenu)
package com.yassernull.robiangameturbo.service

import android.animation.ValueAnimator
import android.app.Dialog
import android.content.Context
import android.content.ContextWrapper
import android.graphics.Color
import android.graphics.ColorMatrix
import android.graphics.ColorMatrixColorFilter
import android.graphics.PixelFormat
import android.graphics.Typeface
import android.graphics.drawable.GradientDrawable
import android.os.Build
import android.os.Handler
import android.os.IBinder
import android.os.Looper
import android.util.TypedValue
import android.view.Gravity
import android.view.MotionEvent
import android.view.View
import android.view.Window
import android.view.WindowManager
import android.view.animation.DecelerateInterpolator
import android.widget.ImageView
import android.widget.TextView
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import androidx.compose.ui.platform.ComposeView
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.LifecycleOwner
import androidx.lifecycle.LifecycleRegistry
import androidx.lifecycle.setViewTreeLifecycleOwner
import androidx.savedstate.SavedStateRegistry
import androidx.savedstate.SavedStateRegistryController
import androidx.savedstate.SavedStateRegistryOwner
import androidx.savedstate.setViewTreeSavedStateRegistryOwner
import com.yassernull.robiangameturbo.R
import com.yassernull.robiangameturbo.config.readCpuInfo
import com.yassernull.robiangameturbo.config.writeCpuModelConfig
import com.yassernull.robiangameturbo.core.OverlayItem
import com.yassernull.robiangameturbo.core.OverlayItems
import com.yassernull.robiangameturbo.system.CpuTuning
import com.yassernull.robiangameturbo.system.DeviceStats
import com.yassernull.robiangameturbo.system.DeviceStatsReader
import com.yassernull.robiangameturbo.system.readGpuName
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
import java.util.Properties
import java.util.concurrent.Executors
import java.util.concurrent.atomic.AtomicBoolean
import java.util.function.Consumer
import kotlin.math.abs

/** Where the controls are shown, and for which game. */
internal interface FloatingControlsOwner {
    val windowType: Int

    /** The window the controls belong to, null for windows over all apps. */
    val windowToken: IBinder?

    /** The game's package, which its settings are saved under. */
    val game: String?
    val virtualMode: Boolean

    /** The engine is in the game's own APK. */
    val patched: Boolean
    fun translated(context: Context): Context
    fun sessionLog(): String

    /** The icon could not be shown. */
    fun failed()
}

internal class FloatingControls(context: Context, private val owner: FloatingControlsOwner) : ContextWrapper(context) {
    private val window: WindowManager
    private var bubble: ImageView? = null
    private var bubbleAttached = false
    private var bubbleAnimator: ValueAnimator? = null
    private var panel: Dialog? = null
    private var panelLifecycleOwner: OverlayLifecycleOwner? = null
    private var panelBlurListener: Consumer<Boolean>? = null
    private var fpsCounter: TextView? = null
    private var fpsCounterAttached = false
    private val bubbleParams: WindowManager.LayoutParams
    private val panelParams: WindowManager.LayoutParams
    private val fpsCounterParams: WindowManager.LayoutParams
    private val handler = Handler(Looper.getMainLooper())
    private val pendingChanges = LinkedHashMap<String, String?>()
    private val configWriter = Runnable { writePendingChanges() }

    // Root commands and the ping wait, so they stay off the main thread.
    private val background = Executors.newSingleThreadExecutor()
    private val statsReader by lazy { DeviceStatsReader(applicationContext, askRoot = !owner.patched) }
    private val statsReading = AtomicBoolean()
    private var statsReadAt = 0L
    private val menu by lazy { Menu() }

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
            y = prefs.getInt("y", dp(220))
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
        fpsCounterParams = WindowManager.LayoutParams(WindowManager.LayoutParams.WRAP_CONTENT, WindowManager.LayoutParams.WRAP_CONTENT, type, WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE or WindowManager.LayoutParams.FLAG_LAYOUT_IN_SCREEN, PixelFormat.TRANSLUCENT).apply {
            gravity = Gravity.TOP or Gravity.START
            x = getSharedPreferences("virtual_fps_overlay", 0).getInt("x", dp(12))
            y = getSharedPreferences("virtual_fps_overlay", 0).getInt("y", dp(155))
        }
        for (params in listOf(bubbleParams, panelParams, fpsCounterParams)) {
            params.token = owner.windowToken
            // A game may turn this off for its own windows; the menu cannot be drawn without it.
            params.flags = params.flags or WindowManager.LayoutParams.FLAG_HARDWARE_ACCELERATED
        }
        fpsCounter = TextView(this).apply {
            setTextSize(TypedValue.COMPLEX_UNIT_SP, 14f)
            setTypeface(Typeface.DEFAULT, Typeface.BOLD)
            setTextColor(Color.WHITE)
            setPadding(dp(12), dp(8), dp(12), dp(8))
            setBackgroundColor(Color.argb(156, 60, 60, 60))
            setOnTouchListener(FpsDragListener())
        }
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
            bubbleParams.y = bubbleParams.y.coerceIn(0, (resources.displayMetrics.heightPixels - dp(BUBBLE_SIZE_DP)).coerceAtLeast(0))
            sizePanelParams()
            updatePanelPosition()
            return
        }
        bubbleParams.x = dockedX(right = getSharedPreferences("virtual_overlay", 0).getBoolean("docked_right", false))
        bubbleParams.y = bubbleParams.y.coerceIn(0, (resources.displayMetrics.heightPixels - dp(BUBBLE_SIZE_DP)).coerceAtLeast(0))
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
        val frameGeneration = values["VIRTUAL_FRAMEGEN_X2"].toBoolean()
        val items = OverlayItems.shown(values).filter { it != OverlayItem.GENERATED || frameGeneration }
        val menuOpen = panel != null
        if (menuOpen || items.any { !it.fromEngine }) readStats(now, withPing = menuOpen || OverlayItem.PING in items)
        if (menuOpen || items.any { it.fromEngine }) menu.frames = readFpsMetrics()
        if (items.isEmpty()) {
            hideFpsCounter()
            return
        }
        val view = fpsCounter ?: return
        val text = floatingCounterText(this, items, menu.frames, menu.stats)
        if (view.text.toString() == text && fpsCounterAttached) return
        view.text = text
        view.measure(
            View.MeasureSpec.makeMeasureSpec(resources.displayMetrics.widthPixels, View.MeasureSpec.AT_MOST),
            View.MeasureSpec.makeMeasureSpec(resources.displayMetrics.heightPixels, View.MeasureSpec.AT_MOST),
        )
        val x = fpsCounterParams.x.coerceIn(0, (resources.displayMetrics.widthPixels - view.measuredWidth).coerceAtLeast(0))
        val y = fpsCounterParams.y.coerceIn(0, (resources.displayMetrics.heightPixels - view.measuredHeight).coerceAtLeast(0))
        if (x != fpsCounterParams.x || y != fpsCounterParams.y) {
            fpsCounterParams.x = x
            fpsCounterParams.y = y
            if (fpsCounterAttached) window.updateViewLayout(view, fpsCounterParams)
        }
        if (!fpsCounterAttached) {
            runCatching { window.addView(view, fpsCounterParams) }
                .onSuccess { fpsCounterAttached = true }
                .onFailure { android.util.Log.e(TAG, "Could not show the FPS counter", it) }
        }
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

    private fun readFpsMetrics(): FrameStats {
        val config = configFile() ?: return FrameStats()
        val now = System.currentTimeMillis()
        var native = 0
        var generated = 0
        var frameTenths = 0
        var frameSources = 0
        config.parentFile?.listFiles { file ->
            file.name.startsWith("${config.name}.fps.") && !file.name.endsWith(".tmp")
        }?.forEach { file ->
            if (now - file.lastModified() !in 0..METRICS_STALE_MS) return@forEach
            val parts = runCatching { file.readText().trim().split(' ') }.getOrNull() ?: return@forEach
            if (parts.size < 3) return@forEach
            native += parts[0].toIntOrNull()?.coerceAtLeast(0) ?: 0
            generated += parts[1].toIntOrNull()?.coerceAtLeast(0) ?: 0
            val tenths = parts[2].toIntOrNull()?.takeIf { it > 0 } ?: return@forEach
            frameTenths += tenths
            frameSources++
        }
        val frameMs = if (frameSources > 0) frameTenths.toDouble() / frameSources / 10.0 else null
        return FrameStats(native, generated, frameMs)
    }

    private fun hideFpsCounter() {
        if (fpsCounterAttached) fpsCounter?.let { runCatching { window.removeView(it) } }
        fpsCounterAttached = false
    }

    private inner class DragListener : View.OnTouchListener {
        private var downX = 0f
        private var downY = 0f
        private var startX = 0
        private var startY = 0
        private var moved = false
        override fun onTouch(view: View, event: MotionEvent): Boolean {
            when (event.action) {
                MotionEvent.ACTION_DOWN -> {
                    bubbleAnimator?.cancel()
                    (view as? ImageView)?.let { setDocked(it, docked = false, animate = true) }
                    downX = event.rawX
                    downY = event.rawY
                    startX = bubbleParams.x
                    startY = bubbleParams.y
                    moved = false
                    return true
                }
                MotionEvent.ACTION_MOVE -> {
                    val dx = (event.rawX - downX).toInt()
                    val dy = (event.rawY - downY).toInt()
                    if (abs(dx) > dp(5) || abs(dy) > dp(5))moved = true
                    bubbleParams.x = (startX + dx).coerceIn(dockedX(right = false), dockedX(right = true))
                    bubbleParams.y = (startY + dy).coerceIn(0, (resources.displayMetrics.heightPixels - dp(BUBBLE_SIZE_DP)).coerceAtLeast(0))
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

    private inner class FpsDragListener : View.OnTouchListener {
        private var downX = 0f
        private var downY = 0f
        private var startX = 0
        private var startY = 0
        override fun onTouch(view: View, event: MotionEvent): Boolean {
            when (event.action) {
                MotionEvent.ACTION_DOWN -> {
                    downX = event.rawX
                    downY = event.rawY
                    startX = fpsCounterParams.x
                    startY = fpsCounterParams.y
                    return true
                }
                MotionEvent.ACTION_MOVE -> {
                    val width = view.width.takeIf { it > 0 } ?: dp(150)
                    val height = view.height.takeIf { it > 0 } ?: dp(40)
                    fpsCounterParams.x = (startX + (event.rawX - downX).toInt()).coerceIn(0, (resources.displayMetrics.widthPixels - width).coerceAtLeast(0))
                    fpsCounterParams.y = (startY + (event.rawY - downY).toInt()).coerceIn(0, (resources.displayMetrics.heightPixels - height).coerceAtLeast(0))
                    window.updateViewLayout(view, fpsCounterParams)
                    return true
                }
                MotionEvent.ACTION_UP -> {
                    getSharedPreferences("virtual_fps_overlay", 0).edit().putInt("x", fpsCounterParams.x).putInt("y", fpsCounterParams.y).apply()
                    return true
                }
            }
            return true
        }
    }

    private class OverlayLifecycleOwner :
        LifecycleOwner,
        SavedStateRegistryOwner {
        private val lifecycleRegistry = LifecycleRegistry(this)
        private val savedStateController = SavedStateRegistryController.create(this)

        init {
            savedStateController.performAttach()
            savedStateController.performRestore(null)
            lifecycleRegistry.handleLifecycleEvent(Lifecycle.Event.ON_CREATE)
            lifecycleRegistry.handleLifecycleEvent(Lifecycle.Event.ON_START)
            lifecycleRegistry.handleLifecycleEvent(Lifecycle.Event.ON_RESUME)
        }

        override val lifecycle: Lifecycle
            get() = lifecycleRegistry

        override val savedStateRegistry: SavedStateRegistry
            get() = savedStateController.savedStateRegistry

        fun destroy() {
            lifecycleRegistry.currentState = Lifecycle.State.DESTROYED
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
        panelLifecycleOwner?.destroy()
        panelLifecycleOwner = null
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
        getSharedPreferences("virtual_overlay", 0).edit().putBoolean("docked_right", right).putInt("y", bubbleParams.y).apply()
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
        val dialog = Dialog(panelContext, R.style.Theme_RGT_FloatingPanel)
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

    private fun readConfig(): Properties = Properties().also { p ->
        runCatching { configFile()?.takeIf(File::isFile)?.inputStream()?.use(p::load) }
    }
    private fun savedValues(): Map<String, String> {
        val config = readConfig()
        return config.stringPropertyNames().associateWith { config.getProperty(it) } applying pendingChanges
    }

    private infix fun Map<String, String>.applying(changes: Map<String, String?>): Map<String, String> {
        if (changes.isEmpty()) return this
        val result = toMutableMap()
        changes.forEach { (key, value) -> if (value == null) result.remove(key) else result[key] = value }
        return result
    }

    private fun writePendingChanges() {
        handler.removeCallbacks(configWriter)
        if (pendingChanges.isEmpty()) return
        val changes = LinkedHashMap(pendingChanges)
        pendingChanges.clear()
        val file = configFile() ?: return
        file.parentFile?.mkdirs()
        val p = readConfig()
        changes.forEach { (key, value) -> if (value == null) p.remove(key) else p.setProperty(key, value) }
        val tmp = File(file.parentFile, file.name + ".tmp")
        tmp.outputStream().use { p.store(it, null) }
        if (!tmp.renameTo(file)) {
            file.outputStream().use { p.store(it, null) }
            tmp.delete()
        }
        if (changes.keys.any { it in CpuTuning.KEYS }) tuneCpu()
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
        override fun save(changes: Map<String, String?>) {
            pendingChanges.putAll(changes)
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

    fun close() {
        panel?.let { dismissPanel() }
        writePendingChanges()
        // Last in the queue, after any settings still being applied.
        if (!owner.patched) inBackground { CpuTuning.restore(applicationContext) }
        background.shutdown()
        hideFpsCounter()
        bubbleAnimator?.cancel()
        if (bubbleAttached) bubble?.let { runCatching { window.removeView(it) } }
        bubbleAttached = false
    }

    private companion object {
        const val TAG = "FloatingControls"
        const val METRICS_STALE_MS = 2_500L
        const val PANEL_WIDTH_DP = 420
        const val PANEL_HEIGHT_DP = 360
        const val STATS_INTERVAL_MS = 1_000L
        const val BUBBLE_SIZE_DP = 48
        const val BUBBLE_SNAP_MS = 220L
        const val DOCKED_ALPHA = .8f

        // How much color a docked icon keeps: 0 is fully gray, 1 is full color.
        const val DOCKED_SATURATION = .5f
        const val CONFIG_DEBOUNCE_MS = 100L

        // The engine publishes its figures while this is on, with or without a counter.
        const val FPS_REPORT_KEY = "VIRTUAL_FPS_REPORT"
    }
}
