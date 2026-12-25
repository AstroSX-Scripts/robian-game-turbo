// Switches and order of the floating counter's figures
package com.yassernull.robiangameturbo.ui.components

import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.KeyboardArrowDown
import androidx.compose.material.icons.filled.KeyboardArrowUp
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Switch
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.key
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.res.stringResource
import com.yassernull.robiangameturbo.R
import com.yassernull.robiangameturbo.overlay.OverlayItem
import com.yassernull.robiangameturbo.overlay.OverlayItems

internal val OverlayItem.title: Int
    get() = when (this) {
        OverlayItem.FPS -> R.string.overlay_fps
        OverlayItem.GENERATED -> R.string.overlay_generated
        OverlayItem.MS -> R.string.overlay_ms
        OverlayItem.CPU_TEMPERATURE -> R.string.overlay_cpu_temperature
        OverlayItem.DEVICE_TEMPERATURE -> R.string.overlay_device_temperature
        OverlayItem.RAM -> R.string.overlay_ram
        OverlayItem.PING -> R.string.overlay_ping
    }

/** [onChange] gets the profile keys to save. */
@Composable
internal fun overlayCounterSettings(values: Map<String, String>, enabled: Boolean = true, onChange: (Map<String, String>) -> Unit) {
    val items = OverlayItems.order(values)
    items.forEachIndexed { index, item ->
        key(item) {
            Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
                Text(stringResource(item.title), style = MaterialTheme.typography.titleMedium, modifier = Modifier.weight(1f))
                IconButton(onClick = { onChange(OverlayItems.move(item, -1, values)) }, enabled = enabled && index > 0) {
                    Icon(Icons.Default.KeyboardArrowUp, contentDescription = stringResource(R.string.menu_move_up))
                }
                IconButton(onClick = { onChange(OverlayItems.move(item, 1, values)) }, enabled = enabled && index < items.lastIndex) {
                    Icon(Icons.Default.KeyboardArrowDown, contentDescription = stringResource(R.string.menu_move_down))
                }
                Switch(checked = OverlayItems.isOn(item, values), enabled = enabled, onCheckedChange = { onChange(OverlayItems.toggle(item, it, values)) })
            }
        }
    }
}
