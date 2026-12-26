// Overview of the in-game menu: the phone's figures, two small charts and performance mode
package com.yassernull.robiangameturbo.ui.menu

import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.TextAutoSize
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Memory
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.graphics.StrokeJoin
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.yassernull.robiangameturbo.R
import com.yassernull.robiangameturbo.core.managers.CpuTuning
import com.yassernull.robiangameturbo.ui.components.switchRow
import java.util.Locale
import kotlin.math.roundToInt

internal const val CHART_SAMPLES = 60

@Composable
internal fun overviewSection(menu: MenuActions) {
    val host = menu.host
    val stats = host.stats
    Row(Modifier.fillMaxWidth().padding(bottom = 8.dp), horizontalArrangement = Arrangement.spacedBy(12.dp)) {
        Text(host.deviceName, style = MaterialTheme.typography.titleMedium, maxLines = 1, overflow = TextOverflow.Ellipsis, modifier = Modifier.weight(1f))
        Text(host.gpuName, style = MaterialTheme.typography.titleMedium, color = MaterialTheme.colorScheme.primary, maxLines = 1)
    }
    val frames = host.frames
    tiles(
        stringResource(R.string.overlay_fps) to if (frames.generated > 0) stringResource(R.string.frames_plus_generated, frames.native, frames.generated) else "${frames.native}",
        stringResource(R.string.overlay_ms) to (frames.frameMs?.let { String.format(Locale.ROOT, "%.1f", it) } ?: "-"),
        stringResource(R.string.overlay_ping) to (stats.ping?.let { stringResource(R.string.unit_ms, it.toString()) } ?: "-"),
    )
    tiles(
        stringResource(R.string.overlay_cpu_temperature) to degrees(stats.cpuTemperature),
        stringResource(R.string.overlay_device_temperature) to degrees(stats.deviceTemperature),
        stringResource(R.string.overlay_ram) to (stats.memoryGib?.let { (used, total) -> stringResource(R.string.memory_gib, used, total) } ?: "-"),
    )
    Row(Modifier.fillMaxWidth().padding(vertical = 4.dp), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
        chart(stringResource(R.string.menu_frame_time), host.frameTimes, stringResource(R.string.unit_ms_short), Modifier.weight(1f))
        chart(stringResource(R.string.overlay_cpu_temperature), host.temperatures, "°", Modifier.weight(1f))
    }
    switchRow(
        title = stringResource(R.string.menu_performance_mode),
        checked = host.values[CpuTuning.PERFORMANCE_KEY].toBoolean() && host.rooted,
        enabled = host.rooted,
        icon = Icons.Default.Memory,
    ) { menu.save(CpuTuning.PERFORMANCE_KEY, it.toString()) }
}

internal fun degrees(value: Int?): String = value?.let { "$it°" } ?: "-"

@Composable
private fun tiles(vararg figures: Pair<String, String>) {
    Row(Modifier.fillMaxWidth().padding(vertical = 4.dp), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
        figures.forEach { (label, value) ->
            Column(Modifier.weight(1f).tile()) {
                Text(label, style = MaterialTheme.typography.labelSmall, color = MaterialTheme.colorScheme.onSurfaceVariant, maxLines = 1, overflow = TextOverflow.Ellipsis)
                Text(
                    value,
                    style = MaterialTheme.typography.titleMedium,
                    fontWeight = FontWeight.SemiBold,
                    maxLines = 1,
                    autoSize = TextAutoSize.StepBased(10.sp, MaterialTheme.typography.titleMedium.fontSize),
                )
            }
        }
    }
}

@Composable
private fun Modifier.tile(): Modifier = clip(RoundedCornerShape(14.dp)).background(MaterialTheme.colorScheme.onSurface.copy(alpha = .07f)).padding(horizontal = 10.dp, vertical = 8.dp)

/** The last minute of one figure, with its lowest and highest value. */
@Composable
private fun chart(title: String, samples: List<Float>, unit: String, modifier: Modifier) {
    val line = MaterialTheme.colorScheme.primary
    val low = samples.minOrNull() ?: 0f
    val high = samples.maxOrNull() ?: 0f
    Column(modifier.tile()) {
        Text(title, style = MaterialTheme.typography.labelSmall, color = MaterialTheme.colorScheme.onSurfaceVariant, maxLines = 1, overflow = TextOverflow.Ellipsis)
        Canvas(Modifier.fillMaxWidth().height(38.dp).padding(vertical = 4.dp)) {
            if (samples.size < 2) return@Canvas
            val span = (high - low).coerceAtLeast(1f)
            val step = size.width / (CHART_SAMPLES - 1)
            fun at(index: Int) = Offset(size.width - (samples.lastIndex - index) * step, size.height * (1f - (samples[index] - low) / span))
            val path = Path().apply {
                moveTo(at(0).x, at(0).y)
                for (index in 1..samples.lastIndex) lineTo(at(index).x, at(index).y)
            }
            drawPath(path, line, style = Stroke(2.dp.toPx(), cap = StrokeCap.Round, join = StrokeJoin.Round))
        }
        Text(
            if (samples.isEmpty()) "-" else stringResource(R.string.value_range, low.roundToInt(), high.roundToInt(), unit),
            style = MaterialTheme.typography.labelSmall,
            color = MaterialTheme.colorScheme.onSurfaceVariant,
        )
    }
}
