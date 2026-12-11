package com.yassernull.nullgameturbo.ui.home

import android.app.ActivityManager
import android.content.Context
import android.opengl.EGL14
import android.opengl.EGLConfig
import android.opengl.GLES20
import android.os.Build
import android.provider.Settings
import androidx.compose.foundation.layout.Column
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.produceState
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Shadow
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.style.LineHeightStyle
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.em
import com.yassernull.nullgameturbo.R
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext
import kotlin.math.ceil

internal data class DeviceInfo(val phoneName: String, val gpu: String?, val ramGb: Int)

/**
 * The phone's name, GPU and RAM, as plain text with no background, in tight
 * lines aligned to the right edge in either language.
 */
@Composable
internal fun deviceInfo(modifier: Modifier = Modifier) {
    val context = LocalContext.current
    val info by produceState<DeviceInfo?>(null, context) {
        value = withContext(Dispatchers.IO) { readDeviceInfo(context) }
    }
    val current = info ?: return
    // A soft shadow keeps the text readable over the moving glows.
    val style = MaterialTheme.typography.bodySmall.copy(
        shadow = Shadow(Color.Black.copy(alpha = .45f), Offset(0f, 1f), blurRadius = 6f),
        textAlign = TextAlign.Right,
        lineHeight = 1.15.em,
        lineHeightStyle = LineHeightStyle(LineHeightStyle.Alignment.Center, LineHeightStyle.Trim.Both),
    )
    val color = MaterialTheme.colorScheme.onBackground.copy(alpha = .85f)
    Column(modifier, horizontalAlignment = Alignment.End) {
        Text(stringResource(R.string.home_phone_name, current.phoneName), style = style, color = color, maxLines = 1, overflow = TextOverflow.Ellipsis)
        current.gpu?.let {
            Text(stringResource(R.string.home_gpu, it), style = style, color = color, maxLines = 1, overflow = TextOverflow.Ellipsis)
        }
        if (current.ramGb > 0) Text(stringResource(R.string.home_ram, current.ramGb), style = style, color = color, maxLines = 1)
    }
}

// The GPU name needs a short-lived OpenGL context, so it is read once per process.
@Volatile private var cachedGpu: String? = null
@Volatile private var gpuRead = false

private fun readDeviceInfo(context: Context): DeviceInfo {
    // The name the user sees in the phone's settings, which is usually its model name.
    val userName = if (Build.VERSION.SDK_INT >= 25) {
        runCatching { Settings.Global.getString(context.contentResolver, Settings.Global.DEVICE_NAME) }.getOrNull()
    } else {
        null
    }
    val phoneName = userName?.takeIf { it.isNotBlank() }
        ?: "${Build.MANUFACTURER.replaceFirstChar { it.uppercase() }} ${Build.MODEL}".trim()
    if (!gpuRead) {
        cachedGpu = runCatching { gpuRenderer() }.getOrNull()
        gpuRead = true
    }
    val memory = ActivityManager.MemoryInfo()
    (context.getSystemService(Context.ACTIVITY_SERVICE) as? ActivityManager)?.getMemoryInfo(memory)
    // The system reserves part of the memory, so 11.4 GB reported is a 12 GB phone.
    val ramGb = ceil(memory.totalMem / (1024.0 * 1024.0 * 1024.0)).toInt()
    return DeviceInfo(phoneName, cachedGpu, ramGb)
}

private fun gpuRenderer(): String? {
    val display = EGL14.eglGetDisplay(EGL14.EGL_DEFAULT_DISPLAY)
    if (display == EGL14.EGL_NO_DISPLAY) return null
    val version = IntArray(2)
    if (!EGL14.eglInitialize(display, version, 0, version, 1)) return null
    var context = EGL14.EGL_NO_CONTEXT
    var surface = EGL14.EGL_NO_SURFACE
    try {
        val configs = arrayOfNulls<EGLConfig>(1)
        val count = IntArray(1)
        val attributes = intArrayOf(
            EGL14.EGL_RENDERABLE_TYPE, EGL14.EGL_OPENGL_ES2_BIT,
            EGL14.EGL_SURFACE_TYPE, EGL14.EGL_PBUFFER_BIT,
            EGL14.EGL_NONE,
        )
        if (!EGL14.eglChooseConfig(display, attributes, 0, configs, 0, 1, count, 0) || count[0] == 0) return null
        context = EGL14.eglCreateContext(display, configs[0], EGL14.EGL_NO_CONTEXT, intArrayOf(EGL14.EGL_CONTEXT_CLIENT_VERSION, 2, EGL14.EGL_NONE), 0)
        surface = EGL14.eglCreatePbufferSurface(display, configs[0], intArrayOf(EGL14.EGL_WIDTH, 1, EGL14.EGL_HEIGHT, 1, EGL14.EGL_NONE), 0)
        if (context == EGL14.EGL_NO_CONTEXT || surface == EGL14.EGL_NO_SURFACE) return null
        if (!EGL14.eglMakeCurrent(display, surface, surface, context)) return null
        return GLES20.glGetString(GLES20.GL_RENDERER)?.trim()?.takeIf { it.isNotEmpty() }
    } finally {
        // The display stays initialized: the app's own drawing uses it too.
        EGL14.eglMakeCurrent(display, EGL14.EGL_NO_SURFACE, EGL14.EGL_NO_SURFACE, EGL14.EGL_NO_CONTEXT)
        if (surface != EGL14.EGL_NO_SURFACE) EGL14.eglDestroySurface(display, surface)
        if (context != EGL14.EGL_NO_CONTEXT) EGL14.eglDestroyContext(display, context)
        EGL14.eglReleaseThread()
    }
}
