package com.yassernull.nullgameturbo.service

import android.animation.ValueAnimator
import android.app.ActivityManager
import android.app.Dialog
import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.Service
import android.content.Context
import android.content.Intent
import android.content.pm.ServiceInfo
import android.content.res.Configuration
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
import android.os.SystemClock
import android.provider.Settings
import android.util.TypedValue
import android.view.Gravity
import android.view.MotionEvent
import android.view.View
import android.view.Window
import android.view.WindowManager
import android.view.animation.DecelerateInterpolator
import android.widget.ImageView
import android.widget.TextView
import androidx.compose.foundation.layout.padding
import androidx.compose.runtime.mutableStateOf
import androidx.compose.ui.Modifier
import androidx.compose.ui.unit.dp
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.LifecycleOwner
import androidx.lifecycle.LifecycleRegistry
import androidx.lifecycle.setViewTreeLifecycleOwner
import androidx.savedstate.SavedStateRegistry
import androidx.savedstate.SavedStateRegistryController
import androidx.savedstate.SavedStateRegistryOwner
import androidx.savedstate.setViewTreeSavedStateRegistryOwner
import com.yassernull.nullgameturbo.R
import com.yassernull.nullgameturbo.core.VirtualMode
import com.yassernull.nullgameturbo.ui.components.ColorCorrectionValues
import com.yassernull.nullgameturbo.ui.components.FLOATING_PANEL_BLUR
import com.yassernull.nullgameturbo.ui.components.FLOATING_PANEL_MAX_BLUR_DP
import com.yassernull.nullgameturbo.ui.components.floatingFpsText
import com.yassernull.nullgameturbo.ui.components.floatingPanel
import com.yassernull.nullgameturbo.ui.components.gameColorCorrectionSettings
import com.yassernull.nullgameturbo.ui.components.touchSensitivitySettings
import com.yassernull.nullgameturbo.utils.LocaleHelper
import java.io.File
import java.util.Properties
import java.util.function.Consumer
import kotlin.math.abs

// Set by the home screen when it opened a game itself, outside the virtual space.
private const val EXTRA_LAUNCHED_GAME = "ngt_launched_game"

/**
 * Shows the floating icon over [game], which the home screen just opened outside
 * the virtual space. Without the permission to draw over other apps it shows
 * nothing and returns false.
 */
internal fun showFloatingControlsFor(context: Context, game: String): Boolean {
    if (Build.VERSION.SDK_INT >= 23 && !Settings.canDrawOverlays(context)) return false
    val intent = Intent(context, VirtualOverlayService::class.java).putExtra(EXTRA_LAUNCHED_GAME, game)
    return runCatching {
        if (Build.VERSION.SDK_INT >= 26) context.startForegroundService(intent) else context.startService(intent)
    }.isSuccess
}

class VirtualOverlayService : Service() {
    private data class FpsMetrics(val native: Int, val generated: Int, val frameMs: Double?)

    private lateinit var window: WindowManager
    private var bubble: ImageView? = null
    private var bubbleAttached = false
    private var bubbleAnimator: ValueAnimator? = null
    private var panel: Dialog? = null
    private var panelLifecycleOwner: OverlayLifecycleOwner? = null
    private var panelBlurListener: Consumer<Boolean>? = null
    private var fpsCounter: TextView? = null
    private var fpsCounterAttached = false
    private lateinit var bubbleParams: WindowManager.LayoutParams
    private lateinit var panelParams: WindowManager.LayoutParams
    private lateinit var fpsCounterParams: WindowManager.LayoutParams
    private val handler = Handler(Looper.getMainLooper())
    private var pendingColorSettings: ColorCorrectionValues? = null
    private val colorConfigWriter = Runnable { persistPendingColorSettings() }
    private var serviceStartedAt = 0L
    private var overlayAllowed = true

    // Set when the Magisk module's companion opened the controls for a game.
    private var gamePackage: String? = null
    private var lastGuestForegroundAt: Long? = null

    // The home screen opened the game: without word from the module, the game
    // counts as shown while this app is off screen.
    private var launchedByApp = false

    private val guestVisibilityMonitor = object : Runnable {
        override fun run() {
            val now = SystemClock.elapsedRealtime()
            if (hasVisibleGuestProcess()) {
                lastGuestForegroundAt = now
                showBubble()
                syncFpsCounter()
            } else {
                val lastForeground = lastGuestForegroundAt
                val shouldStop = if (lastForeground == null) {
                    now - serviceStartedAt >= STARTUP_TIMEOUT_MS
                } else {
                    now - lastForeground >= HIDE_DELAY_MS
                }
                if (shouldStop) {
                    stopSelf()
                    return
                }
            }
            handler.postDelayed(this, VISIBILITY_CHECK_INTERVAL_MS)
        }
    }

    override fun onBind(intent: android.content.Intent?): IBinder? = null

    // The floating menu, FPS counter and notification follow the app's language.
    override fun attachBaseContext(newBase: Context) {
        super.attachBaseContext(LocaleHelper.wrap(newBase))
    }

    override fun onCreate() {
        super.onCreate()
        if (Build.VERSION.SDK_INT >= 23 && !Settings.canDrawOverlays(this)) {
            // Stopped from onStartCommand, after startForeground when it was required.
            overlayAllowed = false
            return
        }
        serviceStartedAt = SystemClock.elapsedRealtime()
        window = getSystemService(WINDOW_SERVICE) as WindowManager
        val type = if (Build.VERSION.SDK_INT >= 26) WindowManager.LayoutParams.TYPE_APPLICATION_OVERLAY else WindowManager.LayoutParams.TYPE_PHONE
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
            setImageDrawable(getDrawable(com.yassernull.nullgameturbo.R.mipmap.ic_launcher))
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
        fpsCounter = TextView(this).apply {
            setTextSize(TypedValue.COMPLEX_UNIT_SP, 14f)
            setTypeface(Typeface.DEFAULT, Typeface.BOLD)
            setTextColor(Color.WHITE)
            setPadding(dp(12), dp(8), dp(12), dp(8))
            setBackgroundColor(Color.argb(156, 60, 60, 60))
            setOnTouchListener(FpsDragListener())
        }
        handler.post(guestVisibilityMonitor)
    }

    override fun onStartCommand(intent: android.content.Intent?, flags: Int, startId: Int): Int {
        intent?.getStringExtra(EXTRA_GAME)?.takeIf { PACKAGE_NAME.matches(it) }?.let { game ->
            // Started by the module's companion with startForegroundService.
            startAsForeground()
            if (gamePackage != game) {
                gamePackage = game
                lastGuestForegroundAt = null
                serviceStartedAt = SystemClock.elapsedRealtime()
            }
        }
        intent?.getStringExtra(EXTRA_LAUNCHED_GAME)?.takeIf { PACKAGE_NAME.matches(it) }?.let { game ->
            // Started by the home screen with startForegroundService.
            startAsForeground()
            launchedByApp = true
            if (gamePackage != game) {
                gamePackage = game
                lastGuestForegroundAt = null
                serviceStartedAt = SystemClock.elapsedRealtime()
            }
        }
        if (!overlayAllowed) stopSelf()
        return START_NOT_STICKY
    }

    private fun startAsForeground() {
        if (Build.VERSION.SDK_INT < 26) return
        runCatching {
            val manager = getSystemService(NotificationManager::class.java)
            manager.createNotificationChannel(
                NotificationChannel(NOTIFICATION_CHANNEL, getString(R.string.app_name), NotificationManager.IMPORTANCE_MIN),
            )
            val notification = Notification.Builder(this, NOTIFICATION_CHANNEL)
                .setSmallIcon(R.mipmap.ic_launcher)
                .setContentTitle(getString(R.string.app_name))
                .setOngoing(true)
                .build()
            if (Build.VERSION.SDK_INT >= 34) {
                startForeground(NOTIFICATION_ID, notification, ServiceInfo.FOREGROUND_SERVICE_TYPE_SPECIAL_USE)
            } else {
                startForeground(NOTIFICATION_ID, notification)
            }
        }.onFailure {
            android.util.Log.e(TAG, "Could not start the floating controls in the foreground", it)
            stopSelf()
        }
    }

    private fun hasVisibleGuestProcess(): Boolean {
        gamePackage?.let { game ->
            // Written every second by the module's companion while the game runs.
            val now = System.currentTimeMillis()
            val reports = File(filesDir, "config").listFiles { file -> file.name.startsWith("$game.visible.") && !file.name.endsWith(".tmp") }
                .orEmpty()
                .filter { now - it.lastModified() in 0..VISIBILITY_STALE_MS }
            if (reports.isNotEmpty() || !launchedByApp) {
                return reports.any { runCatching { it.readText().trim() == "1" }.getOrDefault(false) }
            }
            return !appOnScreen()
        }
        val activityManager = getSystemService(ACTIVITY_SERVICE) as ActivityManager
        val guestProcessPrefix = "$packageName:p"
        return activityManager.runningAppProcesses.orEmpty().any { process ->
            process.processName.startsWith(guestProcessPrefix) &&
                process.importance <= ActivityManager.RunningAppProcessInfo.IMPORTANCE_VISIBLE
        }
    }

    // True while one of this app's own screens is in front.
    private fun appOnScreen(): Boolean {
        val activityManager = getSystemService(ACTIVITY_SERVICE) as ActivityManager
        return activityManager.runningAppProcesses.orEmpty().any { process ->
            process.processName == packageName &&
                process.importance == ActivityManager.RunningAppProcessInfo.IMPORTANCE_FOREGROUND
        }
    }

    // The screen turned (a game can run in portrait): an open menu is resized to
    // fit and moved back on screen, and a docked icon stays on its edge of the new width.
    override fun onConfigurationChanged(newConfig: Configuration) {
        super.onConfigurationChanged(newConfig)
        if (!::bubbleParams.isInitialized) return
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
                stopSelf()
            }
    }

    private fun syncFpsCounter() {
        val config = readConfig()
        if (!config.getProperty("VIRTUAL_FPS_OVERLAY", "false").toBoolean()) {
            hideFpsCounter()
            return
        }
        val view = fpsCounter ?: return
        val metrics = readFpsMetrics()
        val generated = if (config.getProperty("VIRTUAL_FRAMEGEN_X2", "false").toBoolean()) metrics.generated else null
        val frameMs = if (config.getProperty("VIRTUAL_MS_COUNTER", "false").toBoolean()) metrics.frameMs else null
        val text = floatingFpsText(this, metrics.native, generated, frameMs)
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

    private fun readFpsMetrics(): FpsMetrics {
        val config = configFile() ?: return FpsMetrics(0, 0, null)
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
        return FpsMetrics(native, generated, frameMs)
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

    // Square: the same width and height, as large as fits the screen up to PANEL_SIZE_DP.
    private fun sizePanelParams() {
        val metrics = resources.displayMetrics
        val side = minOf(dp(PANEL_SIZE_DP), metrics.widthPixels - dp(16), metrics.heightPixels - dp(24)).coerceAtLeast(dp(180))
        panelParams.width = side
        panelParams.height = side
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
        val colorSettings = mutableStateOf(readGameColorSettings())

        @Suppress("DEPRECATION")
        val panelContext = runCatching {
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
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
        // A window context may not carry the service's language, so the menu gets its own.
        val compose = androidx.compose.ui.platform.ComposeView(LocaleHelper.wrap(panelContext)).apply {
            setViewTreeLifecycleOwner(lifecycleOwner)
            setViewTreeSavedStateRegistryOwner(lifecycleOwner)
            setContent {
                com.yassernull.nullgameturbo.ui.theme.nullGameTurboTheme {
                    val config = readConfig()
                    val settingValues = config.stringPropertyNames().associateWith { config.getProperty(it) }
                    floatingPanel(blurred = blurred.value, onHide = ::dismissPanel) {
                        androidx.compose.material3.Text(androidx.compose.ui.res.stringResource(R.string.section_graphics), style = androidx.compose.material3.MaterialTheme.typography.titleMedium)
                        com.yassernull.nullgameturbo.ui.components.gameFpsSlider(
                            storedValue = settingValues["GAME_FPS"].orEmpty(),
                            unlockValue = settingValues["VIRTUAL_UNLOCK_FPS"].orEmpty(),
                            onUnlockValueChange = { updateConfig("VIRTUAL_UNLOCK_FPS", it) },
                            onValueChange = { updateConfig("GAME_FPS", it) },
                        )
                        com.yassernull.nullgameturbo.ui.components.antiAliasingSettings(
                            values = settingValues,
                            onSettingChange = { key, value -> updateConfig(key, value) },
                        )
                        androidx.compose.material3.Text(androidx.compose.ui.res.stringResource(R.string.section_screen), style = androidx.compose.material3.MaterialTheme.typography.titleMedium)
                        com.yassernull.nullgameturbo.ui.components.screenFpsSlider(
                            storedValue = settingValues["SCREEN_FPS"].orEmpty(),
                            onValueChange = { updateConfig("SCREEN_FPS", it) },
                        )
                        com.yassernull.nullgameturbo.ui.components.frameBlendingSettings(
                            values = settingValues,
                            onSettingChange = { key, value -> updateConfig(key, value) },
                        )
                        com.yassernull.nullgameturbo.ui.components.fpsCounterSettings(
                            storedValue = settingValues["VIRTUAL_FPS_OVERLAY"].orEmpty(),
                            onValueChange = { updateConfig("VIRTUAL_FPS_OVERLAY", it) },
                        )
                        com.yassernull.nullgameturbo.ui.components.msCounterSettings(
                            storedValue = settingValues["VIRTUAL_MS_COUNTER"].orEmpty(),
                            enabled = settingValues["VIRTUAL_FPS_OVERLAY"] == "true",
                            onValueChange = { updateConfig("VIRTUAL_MS_COUNTER", it) },
                        )
                        androidx.compose.material3.HorizontalDivider(Modifier.padding(vertical = 8.dp))
                        androidx.compose.material3.Text(androidx.compose.ui.res.stringResource(R.string.section_touch), style = androidx.compose.material3.MaterialTheme.typography.titleMedium)
                        touchSensitivitySettings(settingValues) { key, value -> updateConfig(key, value) }
                        androidx.compose.material3.HorizontalDivider(Modifier.padding(vertical = 8.dp))
                        com.yassernull.nullgameturbo.ui.components.frameGenerationSettings(
                            values = settingValues,
                            showMotionOptions = true,
                            onSettingChange = { key, value -> updateConfig(key, value) },
                        )
                        androidx.compose.material3.HorizontalDivider(Modifier.padding(vertical = 8.dp))
                        com.yassernull.nullgameturbo.ui.components.motionBlurSettings(
                            values = settingValues,
                            onSettingChange = { key, value -> updateConfig(key, value) },
                        )
                        androidx.compose.material3.HorizontalDivider(Modifier.padding(vertical = 8.dp))
                        gameColorCorrectionSettings(colorSettings.value) { values ->
                            colorSettings.value = values
                            pendingColorSettings = values
                            handler.removeCallbacks(colorConfigWriter)
                            handler.postDelayed(colorConfigWriter, COLOR_CONFIG_DEBOUNCE_MS)
                        }
                    }
                }
            }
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

    // The game the module opened the controls for; otherwise the package launched in the
    // virtual environment, or the app selected in the settings screen.
    private fun configFile(): File? {
        gamePackage?.let { return File(File(filesDir, "config"), it) }
        val virtual = getSharedPreferences("virtual_session", Context.MODE_PRIVATE).getString("package", null)
        val selected = getSharedPreferences("null_game_turbo", Context.MODE_PRIVATE).getString("active_package", null)
        val virtualMode = VirtualMode.isOn(this)
        return (if (virtualMode) virtual ?: selected else selected ?: virtual)?.let { File(File(filesDir, "config"), it) }
    }
    private fun readGameColorSettings(): ColorCorrectionValues {
        val config = readConfig()
        return ColorCorrectionValues(
            red = config.getProperty("VIRTUAL_COLOR_RED")?.toIntOrNull()?.coerceIn(0, 255) ?: 255,
            green = config.getProperty("VIRTUAL_COLOR_GREEN")?.toIntOrNull()?.coerceIn(0, 255) ?: 255,
            blue = config.getProperty("VIRTUAL_COLOR_BLUE")?.toIntOrNull()?.coerceIn(0, 255) ?: 255,
            saturation = config.getProperty("VIRTUAL_COLOR_SATURATION")?.toIntOrNull()?.coerceIn(0, 200) ?: 100,
        )
    }
    private fun readConfig(): Properties = Properties().also { p ->
        runCatching { configFile()?.takeIf(File::isFile)?.inputStream()?.use(p::load) }
    }
    private fun updateConfig(key: String, value: String) {
        updateConfigValues(mapOf(key to value))
    }
    private fun updateConfigValues(values: Map<String, String>) {
        val file = configFile() ?: return
        file.parentFile?.mkdirs()
        val p = readConfig()
        values.forEach { (key, value) -> p.setProperty(key, value) }
        val tmp = File(file.parentFile, file.name + ".tmp")
        tmp.outputStream().use { p.store(it, null) }
        if (!tmp.renameTo(file)) {
            file.outputStream().use { p.store(it, null) }
            tmp.delete()
        }
    }
    private fun persistPendingColorSettings() {
        val values = pendingColorSettings ?: return
        pendingColorSettings = null
        updateConfigValues(
            mapOf(
                "VIRTUAL_COLOR_RED" to values.red.toString(),
                "VIRTUAL_COLOR_GREEN" to values.green.toString(),
                "VIRTUAL_COLOR_BLUE" to values.blue.toString(),
                "VIRTUAL_COLOR_SATURATION" to values.saturation.toString(),
            ),
        )
    }
    private fun dp(value: Int) = (value * resources.displayMetrics.density).toInt()
    private fun panelBlurRadius() = (dp(FLOATING_PANEL_MAX_BLUR_DP) * FLOATING_PANEL_BLUR).toInt().coerceAtLeast(1)
    override fun onDestroy() {
        handler.removeCallbacks(guestVisibilityMonitor)
        handler.removeCallbacks(colorConfigWriter)
        persistPendingColorSettings()
        panel?.let { dismissPanel() }
        hideFpsCounter()
        bubbleAnimator?.cancel()
        if (bubbleAttached) bubble?.let { window.removeView(it) }
        super.onDestroy()
    }

    private companion object {
        const val TAG = "VirtualOverlayService"
        const val VISIBILITY_CHECK_INTERVAL_MS = 500L
        const val HIDE_DELAY_MS = 1_250L
        const val STARTUP_TIMEOUT_MS = 20_000L
        const val METRICS_STALE_MS = 2_500L
        const val PANEL_SIZE_DP = 360
        const val BUBBLE_SIZE_DP = 48
        const val BUBBLE_SNAP_MS = 220L
        const val DOCKED_ALPHA = .8f

        // How much color a docked icon keeps: 0 is fully gray, 1 is full color.
        const val DOCKED_SATURATION = .5f
        const val COLOR_CONFIG_DEBOUNCE_MS = 100L
        const val VISIBILITY_STALE_MS = 3_500L
        const val EXTRA_GAME = "rgt_game"
        const val NOTIFICATION_CHANNEL = "floating_controls"
        const val NOTIFICATION_ID = 0x5247
        val PACKAGE_NAME = Regex("[A-Za-z][A-Za-z0-9_]*(\\.[A-Za-z][A-Za-z0-9_]*)+")
    }
}
