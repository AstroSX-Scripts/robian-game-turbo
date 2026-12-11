package com.yassernull.rootgameturbo.ui.components

import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.wrapContentSize
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.ArrowDropDown
import androidx.compose.material3.DropdownMenu
import androidx.compose.material3.DropdownMenuItem
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.unit.dp
import com.yassernull.rootgameturbo.R
import com.yassernull.rootgameturbo.core.Upscaler

/**
 * Upscaler choice for a virtual app. It has an effect only below 100%
 * resolution. OpenGL ES games pick up a new value within a frame or two;
 * Vulkan games when they next recreate their swapchain (they are asked to).
 */
@Composable
fun upscalerSettings(
    storedValue: String,
    resolutionReduced: Boolean,
    enabled: Boolean = true,
    onValueChange: (String) -> Unit,
) {
    var selected by remember(storedValue) {
        mutableStateOf(storedValue.takeIf { it in Upscaler.options } ?: Upscaler.OFF)
    }
    var expanded by remember { mutableStateOf(false) }
    Column(Modifier.fillMaxWidth().padding(vertical = 6.dp)) {
        Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
            Column(Modifier.weight(1f).clickable(enabled = enabled) { expanded = true }.padding(vertical = 2.dp)) {
                Text(stringResource(R.string.upscaler_title), style = MaterialTheme.typography.titleMedium)
                Text(selected, style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.onSurfaceVariant)
            }
            Box(Modifier.wrapContentSize(Alignment.TopEnd)) {
                IconButton(onClick = { expanded = true }, enabled = enabled) {
                    Icon(Icons.Default.ArrowDropDown, contentDescription = stringResource(R.string.upscaler_select))
                }
                DropdownMenu(expanded = expanded, onDismissRequest = { expanded = false }) {
                    Upscaler.options.forEach { option ->
                        val active = option == selected
                        DropdownMenuItem(
                            modifier = if (active) Modifier.background(MaterialTheme.colorScheme.secondaryContainer) else Modifier,
                            text = {
                                Text(
                                    option,
                                    color = if (active) MaterialTheme.colorScheme.onSecondaryContainer else MaterialTheme.colorScheme.onSurface,
                                )
                            },
                            onClick = {
                                expanded = false
                                if (option != selected) {
                                    selected = option
                                    onValueChange(option)
                                }
                            },
                        )
                    }
                }
            }
        }
        Text(
            stringResource(Upscaler.descriptionRes(selected)) + when {
                selected == Upscaler.OFF -> ""
                !resolutionReduced -> stringResource(R.string.upscaler_needs_lower_resolution)
                else -> stringResource(R.string.upscaler_supported_games)
            },
            style = MaterialTheme.typography.bodySmall,
            color = MaterialTheme.colorScheme.onSurfaceVariant,
        )
    }
}
