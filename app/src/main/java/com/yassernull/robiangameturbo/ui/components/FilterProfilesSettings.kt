// The game's filter profiles and their filters, shared by the game settings and the in-game menu
package com.yassernull.robiangameturbo.ui.components

import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.selection.selectable
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.ArrowBack
import androidx.compose.material.icons.filled.AutoAwesome
import androidx.compose.material.icons.filled.Brightness4
import androidx.compose.material.icons.filled.Brightness7
import androidx.compose.material.icons.filled.ColorLens
import androidx.compose.material.icons.filled.Colorize
import androidx.compose.material.icons.filled.Contrast
import androidx.compose.material.icons.filled.Delete
import androidx.compose.material.icons.filled.Edit
import androidx.compose.material.icons.filled.Exposure
import androidx.compose.material.icons.filled.Gradient
import androidx.compose.material.icons.filled.InvertColors
import androidx.compose.material.icons.filled.Thermostat
import androidx.compose.material.icons.filled.Tune
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.RadioButton
import androidx.compose.material3.Slider
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import com.yassernull.robiangameturbo.R
import com.yassernull.robiangameturbo.core.preferences.FilterProfile
import com.yassernull.robiangameturbo.core.preferences.FilterProfiles
import kotlin.math.roundToInt

/**
 * The game's filter profiles, from its settings [values]. Opening one makes it
 * the active one and shows its filters. The last profile cannot be deleted, so
 * one is always active. [onSave] gets the settings to change (null removes
 * one), and [askName] asks for a profile's new name: the game settings and the
 * in-game menu each do these their own way, and keep the same settings.
 */
@Composable
internal fun filterProfilesSettings(
    values: Map<String, String>,
    onSave: (Map<String, String?>) -> Unit,
    askName: (title: String, current: String, onDone: (String) -> Unit) -> Unit,
) {
    val profiles = FilterProfiles.read(values)
    val active = FilterProfiles.active(values, profiles.size)
    var open by remember { mutableStateOf(false) }
    fun save(list: List<FilterProfile>, chosen: Int) = onSave(FilterProfiles.changes(list, chosen))

    if (open) {
        profileFilters(profileName(profiles[active], active), profiles[active], onBack = { open = false }) { changes ->
            save(profiles.toMutableList().also { it[active] = profiles[active].with(changes) }, active)
        }
        return
    }
    val renameTitle = stringResource(R.string.filter_profile_rename)
    profiles.forEachIndexed { index, profile ->
        val name = profileName(profile, index)
        profileRow(
            name = name,
            active = index == active,
            canDelete = profiles.size > 1,
            onOpen = {
                save(profiles, index)
                open = true
            },
            onRename = {
                askName(renameTitle, name) { typed ->
                    if (typed.isNotEmpty()) save(profiles.toMutableList().also { it[index] = profile.copy(name = typed) }, active)
                }
            },
            onDelete = {
                val chosen = when {
                    index < active -> active - 1
                    index == active -> 0
                    else -> active
                }
                save(profiles.filterIndexed { at, _ -> at != index }, chosen)
            },
        )
    }
    Spacer(Modifier.height(8.dp))
    val newName = stringResource(R.string.filter_profile_number, profiles.size + 1)
    OutlinedButton(
        onClick = {
            save(profiles + FilterProfile(newName), profiles.size)
            open = true
        },
        modifier = Modifier.fillMaxWidth(),
    ) { Text(stringResource(R.string.filter_profile_new)) }
}

@Composable
private fun profileName(profile: FilterProfile, index: Int): String = when {
    profile.name.isNotEmpty() -> profile.name
    index == 0 -> stringResource(R.string.filter_profile_default)
    else -> stringResource(R.string.filter_profile_number, index + 1)
}

@Composable
private fun profileRow(name: String, active: Boolean, canDelete: Boolean, onOpen: () -> Unit, onRename: () -> Unit, onDelete: () -> Unit) {
    Row(Modifier.fillMaxWidth().clickable(onClick = onOpen), verticalAlignment = Alignment.CenterVertically) {
        RadioButton(selected = active, onClick = onOpen)
        Text(name, Modifier.weight(1f), maxLines = 1, overflow = TextOverflow.Ellipsis)
        IconButton(onClick = onRename) { Icon(Icons.Default.Edit, contentDescription = stringResource(R.string.filter_profile_rename)) }
        IconButton(onClick = onDelete, enabled = canDelete) { Icon(Icons.Default.Delete, contentDescription = stringResource(R.string.filter_profile_delete)) }
    }
}

/** One kind of filter: a button in the grid, and the controls it opens. */
private enum class Filter(val label: Int, val icon: ImageVector, val keys: List<String>) {
    EXPOSURE(R.string.filter_exposure, Icons.Default.Exposure, listOf("FILTER_EXPOSURE")),
    CONTRAST(R.string.filter_contrast, Icons.Default.Contrast, listOf("FILTER_CONTRAST")),
    SATURATION(R.string.filter_saturation, Icons.Default.InvertColors, listOf("FILTER_SATURATION")),
    VIBRANCE(R.string.filter_vibrance, Icons.Default.AutoAwesome, listOf("FILTER_VIBRANCE")),
    TEMPERATURE(R.string.filter_temperature, Icons.Default.Thermostat, listOf("FILTER_TEMPERATURE")),
    TINT(R.string.filter_tint, Icons.Default.Colorize, listOf("FILTER_TINT")),
    SHADOWS(R.string.filter_shadows, Icons.Default.Brightness4, listOf("FILTER_SHADOWS")),
    HIGHLIGHTS(R.string.filter_highlights, Icons.Default.Brightness7, listOf("FILTER_HIGHLIGHTS")),
    HUE(R.string.filter_hue, Icons.Default.Gradient, listOf("FILTER_HUE")),
    COLOR_BALANCE(R.string.filter_color_balance, Icons.Default.Tune, listOf("FILTER_RED", "FILTER_GREEN", "FILTER_BLUE")),
    HSL(R.string.filter_hsl, Icons.Default.ColorLens, listOf("FILTER_HSL")),
}

/** The colors HSL changes one by one, in the order of FILTER_HSL. */
private val HSL_COLORS = listOf(
    R.string.filter_color_red to Color(0xFFE53935),
    R.string.filter_color_yellow to Color(0xFFFDD835),
    R.string.filter_color_green to Color(0xFF43A047),
    R.string.filter_color_cyan to Color(0xFF00ACC1),
    R.string.filter_color_blue to Color(0xFF1E88E5),
    R.string.filter_color_magenta to Color(0xFFD81B60),
)

/** The open profile, [name]: its filters as a grid of buttons, or the one open. [onChange] gets the settings that changed. */
@Composable
private fun profileFilters(name: String, profile: FilterProfile, onBack: () -> Unit, onChange: (Map<String, String?>) -> Unit) {
    var filter by remember { mutableStateOf<Filter?>(null) }
    val open = filter
    Row(verticalAlignment = Alignment.CenterVertically) {
        IconButton(onClick = { if (open == null) onBack() else filter = null }) {
            Icon(Icons.AutoMirrored.Filled.ArrowBack, contentDescription = stringResource(R.string.action_back))
        }
        Text(
            if (open == null) name else stringResource(open.label),
            style = MaterialTheme.typography.titleMedium,
            maxLines = 1,
            overflow = TextOverflow.Ellipsis,
            modifier = Modifier.padding(start = 4.dp),
        )
    }
    if (open == null) {
        filterGrid(profile) { filter = it }
        Spacer(Modifier.height(8.dp))
        OutlinedButton(onClick = { onChange(FilterProfiles.DEFAULTS.keys.associateWith { null }) }, modifier = Modifier.fillMaxWidth()) { Text(stringResource(R.string.action_reset)) }
        return
    }
    fun number(key: String) = profile.value(key).toIntOrNull() ?: FilterProfiles.DEFAULTS.getValue(key).toInt()
    when (open) {
        Filter.SATURATION -> filterSlider(stringResource(open.label), number("FILTER_SATURATION"), 0..200, percentText) { onChange(mapOf("FILTER_SATURATION" to it.toString())) }
        Filter.HUE -> filterSlider(stringResource(open.label), number("FILTER_HUE"), -180..180, degreesText) { onChange(mapOf("FILTER_HUE" to it.toString())) }
        Filter.COLOR_BALANCE -> listOf(
            R.string.filter_color_red to "FILTER_RED",
            R.string.filter_color_green to "FILTER_GREEN",
            R.string.filter_color_blue to "FILTER_BLUE",
        ).forEach { (label, key) -> filterSlider(stringResource(label), number(key), 0..255, plainText) { onChange(mapOf(key to it.toString())) } }
        Filter.HSL -> hslControls(profile.value("FILTER_HSL")) { onChange(mapOf("FILTER_HSL" to it)) }
        else -> open.keys.single().let { key -> filterSlider(stringResource(open.label), number(key), -100..100, signedText) { onChange(mapOf(key to it.toString())) } }
    }
    Spacer(Modifier.height(8.dp))
    OutlinedButton(onClick = { onChange(open.keys.associateWith { null }) }, modifier = Modifier.fillMaxWidth()) { Text(stringResource(R.string.action_reset)) }
}

/** Every filter as a button, as many to a row as fit; a filter in use is tinted. */
@Composable
private fun filterGrid(profile: FilterProfile, onOpen: (Filter) -> Unit) {
    BoxWithConstraints(Modifier.fillMaxWidth()) {
        val columns = (maxWidth / FILTER_BUTTON_WIDTH).toInt().coerceIn(2, 4)
        Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
            Filter.entries.chunked(columns).forEach { row ->
                Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                    row.forEach { filter ->
                        val used = filter.keys.any { it in profile.values }
                        val colors = MaterialTheme.colorScheme
                        Surface(
                            onClick = { onOpen(filter) },
                            shape = RoundedCornerShape(14.dp),
                            color = if (used) colors.primaryContainer else colors.surfaceVariant,
                            contentColor = if (used) colors.onPrimaryContainer else colors.onSurfaceVariant,
                            modifier = Modifier.weight(1f).height(64.dp),
                        ) {
                            Column(Modifier.fillMaxSize(), horizontalAlignment = Alignment.CenterHorizontally, verticalArrangement = Arrangement.Center) {
                                Icon(filter.icon, contentDescription = null)
                                Text(stringResource(filter.label), style = MaterialTheme.typography.labelMedium, maxLines = 1, overflow = TextOverflow.Ellipsis)
                            }
                        }
                    }
                    repeat(columns - row.size) { Spacer(Modifier.weight(1f)) }
                }
            }
        }
    }
}

/** Hue, saturation and lightness of the color picked from [HSL_COLORS]. [bands] is FILTER_HSL. */
@Composable
private fun hslControls(bands: String, onChange: (String) -> Unit) {
    val values = bands.split(',').map { it.trim().toIntOrNull() ?: 0 }.let { it + List(18) { 0 } }.take(18)
    var picked by remember { mutableStateOf(0) }
    Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceEvenly) {
        HSL_COLORS.forEachIndexed { index, (label, color) ->
            val selected = index == picked
            val description = stringResource(label)
            Box(
                Modifier.size(36.dp).clip(CircleShape).background(color)
                    .border(if (selected) 3.dp else 0.dp, MaterialTheme.colorScheme.onSurface, CircleShape)
                    .selectable(selected = selected, role = Role.RadioButton, onClick = { picked = index })
                    .semantics { contentDescription = description },
            )
        }
    }
    Text(stringResource(HSL_COLORS[picked].first), style = MaterialTheme.typography.labelLarge, modifier = Modifier.padding(top = 8.dp))
    listOf(R.string.filter_hue, R.string.filter_saturation, R.string.filter_lightness).forEachIndexed { part, label ->
        val at = part * 6 + picked
        filterSlider(stringResource(label), values[at], -100..100, signedText) { value ->
            onChange(values.toMutableList().also { it[at] = value }.joinToString(","))
        }
    }
}

private val FILTER_BUTTON_WIDTH = 110.dp

private val plainText: @Composable (Int) -> String = { it.toString() }
private val signedText: @Composable (Int) -> String = { if (it > 0) "+$it" else it.toString() }
private val percentText: @Composable (Int) -> String = { stringResource(R.string.unit_percent, it) }
private val degreesText: @Composable (Int) -> String = { stringResource(R.string.unit_degrees, it) }

@Composable
private fun filterSlider(label: String, value: Int, range: IntRange, text: @Composable (Int) -> String, onValueChange: (Int) -> Unit) {
    Column(Modifier.fillMaxWidth().padding(top = 4.dp)) {
        Text(stringResource(R.string.label_value, label, text(value)), style = MaterialTheme.typography.labelLarge)
        Slider(
            value = value.toFloat(),
            onValueChange = { onValueChange(it.roundToInt().coerceIn(range)) },
            valueRange = range.first.toFloat()..range.last.toFloat(),
        )
    }
}
