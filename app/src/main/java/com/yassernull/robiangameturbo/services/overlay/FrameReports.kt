// The frame figures the engine writes next to a game's settings
package com.yassernull.robiangameturbo.services.overlay

import com.yassernull.robiangameturbo.ui.components.FrameStats
import java.io.File

/** The engine's figures for the game whose settings are in [config]: the sum of every fresh report next to it. */
internal fun readFrameReports(config: File?): FrameStats {
    if (config == null) return FrameStats()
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

private const val METRICS_STALE_MS = 2_500L
