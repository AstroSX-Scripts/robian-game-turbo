// Text of the floating counter
package com.yassernull.robiangameturbo.ui.components

import android.content.Context
import com.yassernull.robiangameturbo.R
import com.yassernull.robiangameturbo.core.managers.DeviceStats
import com.yassernull.robiangameturbo.services.overlay.OverlayItem

internal data class FrameStats(val native: Int = 0, val generated: Int = 0, val frameMs: Double? = null)

/** One line for each of [items], in their order; "-" where the phone does not tell. */
internal fun floatingCounterText(context: Context, items: List<OverlayItem>, frames: FrameStats, stats: DeviceStats): String = items.joinToString("\n") { item ->
    fun temperature(value: Int?) = value?.let { "$it°" } ?: "-"
    when (item) {
        OverlayItem.FPS -> context.getString(R.string.floating_fps, frames.native)
        OverlayItem.GENERATED -> context.getString(R.string.floating_generated, frames.generated)
        OverlayItem.MS -> frames.frameMs?.let { context.getString(R.string.floating_ms, it) } ?: context.getString(R.string.floating_ms_unknown)
        OverlayItem.CPU_TEMPERATURE -> context.getString(R.string.floating_cpu, temperature(stats.cpuTemperature))
        OverlayItem.DEVICE_TEMPERATURE -> context.getString(R.string.floating_device, temperature(stats.deviceTemperature))
        OverlayItem.RAM -> context.getString(R.string.floating_ram, stats.memoryGib?.let { (used, total) -> context.getString(R.string.memory_gib, used, total) } ?: "-")
        OverlayItem.PING -> context.getString(R.string.floating_ping, stats.ping?.let { context.getString(R.string.unit_ms, it.toString()) } ?: "-")
    }
}
