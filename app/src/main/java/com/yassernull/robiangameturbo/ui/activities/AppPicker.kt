// The list where games are added to and removed from the home screen
package com.yassernull.robiangameturbo.ui.activities

import android.content.Context
import android.content.pm.ApplicationInfo
import android.graphics.drawable.Drawable
import androidx.compose.foundation.Image
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.BasicTextField
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.MoreVert
import androidx.compose.material.icons.filled.Search
import androidx.compose.material3.Checkbox
import androidx.compose.material3.DropdownMenu
import androidx.compose.material3.DropdownMenuItem
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.LocalMinimumInteractiveComponentSize
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.graphics.SolidColor
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import androidx.compose.ui.window.Dialog
import androidx.compose.ui.window.DialogProperties
import androidx.core.graphics.drawable.toBitmap
import com.yassernull.robiangameturbo.R

internal data class InstalledApp(val packageName: String, val label: String, val icon: Drawable, val system: Boolean)

internal fun loadApps(context: Context): List<InstalledApp> {
    @Suppress("DEPRECATION")
    return context.packageManager.getInstalledApplications(0)
        .map { info ->
            InstalledApp(
                info.packageName,
                context.packageManager.getApplicationLabel(info).toString(),
                context.packageManager.getApplicationIcon(info),
                system = (info.flags and ApplicationInfo.FLAG_SYSTEM) != 0,
            )
        }
        .distinctBy { it.packageName }
        .sortedBy { it.label.lowercase() }
}

/**
 * The list where games are added and removed. It is kept compact so a
 * landscape screen shows as many apps as it can: a slim search bar and the
 * three-dot menu at the top, the list filling the rest, and slim Cancel and
 * Save buttons at the bottom.
 */
@OptIn(ExperimentalMaterial3Api::class)
@Composable
internal fun appPicker(
    apps: List<InstalledApp>,
    selected: Set<String>,
    pending: Set<String>,
    onPendingChange: (Set<String>) -> Unit,
    search: String,
    onSearchChange: (String) -> Unit,
    showSystemApps: Boolean,
    onShowSystemAppsChange: (Boolean) -> Unit,
    onSave: () -> Unit,
    onDismiss: () -> Unit,
) {
    val ownPackage = LocalContext.current.packageName
    Dialog(onDismissRequest = onDismiss, properties = DialogProperties(usePlatformDefaultWidth = false)) {
        // No extra room around small controls; the rows are tapped as a whole.
        CompositionLocalProvider(LocalMinimumInteractiveComponentSize provides Dp.Unspecified) {
            Surface(
                shape = RoundedCornerShape(16.dp),
                color = MaterialTheme.colorScheme.surfaceContainerHigh,
                modifier = Modifier.fillMaxWidth(.9f).fillMaxHeight(.94f),
            ) {
                Column(Modifier.padding(horizontal = 8.dp, vertical = 6.dp)) {
                    Row(verticalAlignment = Alignment.CenterVertically) {
                        compactSearchField(search, onSearchChange, Modifier.weight(1f))
                        // The three-dot menu next to the search bar.
                        var pickerMenu by remember { mutableStateOf(false) }
                        Box {
                            IconButton(onClick = { pickerMenu = true }, modifier = Modifier.size(36.dp)) {
                                Icon(Icons.Default.MoreVert, contentDescription = stringResource(R.string.more_options))
                            }
                            DropdownMenu(expanded = pickerMenu, onDismissRequest = { pickerMenu = false }) {
                                DropdownMenuItem(
                                    text = { Text(stringResource(R.string.system_apps)) },
                                    leadingIcon = { Checkbox(checked = showSystemApps, onCheckedChange = null) },
                                    onClick = { onShowSystemAppsChange(!showSystemApps) },
                                )
                            }
                        }
                    }
                    // Games already added stay listed even when system apps are hidden.
                    val matchingApps = apps.filter {
                        (showSystemApps || !it.system || it.packageName in selected) &&
                            (it.label.contains(search, ignoreCase = true) || it.packageName.contains(search, ignoreCase = true))
                    }
                    LazyColumn(Modifier.weight(1f).fillMaxWidth().padding(top = 4.dp)) {
                        items(matchingApps, key = { it.packageName }) { app ->
                            val toggle = { onPendingChange(if (app.packageName in pending) pending - app.packageName else pending + app.packageName) }
                            // Robian Game Turbo itself is listed gray and cannot be picked.
                            val pickable = app.packageName != ownPackage
                            // Slim rows: a small icon and little space above and below.
                            Row(
                                Modifier.fillMaxWidth().alpha(if (pickable) 1f else .38f).clickable(enabled = pickable, onClick = toggle)
                                    .padding(vertical = 2.dp),
                                verticalAlignment = Alignment.CenterVertically,
                            ) {
                                Checkbox(checked = pickable && app.packageName in pending, onCheckedChange = { toggle() }, enabled = pickable)
                                appIcon(app, size = 30.dp)
                                Text(app.label, maxLines = 1, overflow = TextOverflow.Ellipsis, modifier = Modifier.padding(start = 8.dp))
                            }
                        }
                    }
                    Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.End) {
                        val slim = PaddingValues(horizontal = 12.dp)
                        TextButton(onClick = onDismiss, contentPadding = slim, modifier = Modifier.height(36.dp)) {
                            Text(stringResource(R.string.action_cancel))
                        }
                        TextButton(onClick = onSave, contentPadding = slim, modifier = Modifier.height(36.dp)) {
                            Text(stringResource(R.string.action_save))
                        }
                    }
                }
            }
        }
    }
}

// A search box about two thirds the height of a standard text field.
@Composable
private fun compactSearchField(value: String, onValueChange: (String) -> Unit, modifier: Modifier = Modifier) {
    val colors = MaterialTheme.colorScheme
    val style = MaterialTheme.typography.bodyLarge
    Row(
        modifier.height(40.dp).border(1.dp, colors.outline, RoundedCornerShape(20.dp)).padding(horizontal = 12.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        Icon(Icons.Default.Search, contentDescription = null, tint = colors.onSurfaceVariant, modifier = Modifier.size(20.dp))
        Box(Modifier.weight(1f).padding(start = 8.dp), contentAlignment = Alignment.CenterStart) {
            if (value.isEmpty()) Text(stringResource(R.string.search_apps), style = style, color = colors.onSurfaceVariant, maxLines = 1)
            BasicTextField(
                value = value,
                onValueChange = onValueChange,
                singleLine = true,
                textStyle = style.copy(color = colors.onSurface),
                cursorBrush = SolidColor(colors.primary),
                modifier = Modifier.fillMaxWidth(),
            )
        }
    }
}

@Composable
internal fun appIcon(app: InstalledApp, size: Dp = 40.dp) {
    val icon = remember(app.packageName) { app.icon.toBitmap(96, 96).asImageBitmap() }
    Image(bitmap = icon, contentDescription = app.label, modifier = Modifier.size(size))
}
