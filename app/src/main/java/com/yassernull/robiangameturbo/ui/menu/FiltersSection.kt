package com.yassernull.robiangameturbo.ui.menu

import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.ArrowBack
import androidx.compose.material.icons.filled.Delete
import androidx.compose.material.icons.filled.Edit
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.RadioButton
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import com.yassernull.robiangameturbo.R
import com.yassernull.robiangameturbo.config.FilterProfile
import com.yassernull.robiangameturbo.config.FilterProfiles
import com.yassernull.robiangameturbo.ui.components.ColorCorrectionValues
import com.yassernull.robiangameturbo.ui.components.gameColorCorrectionSettings

/**
 * The game's filter profiles. Opening one makes it the active one and shows
 * its filters. The last profile cannot be deleted, so one is always active.
 */
@Composable
internal fun filtersSection(menu: MenuActions) {
    val values = menu.host.values
    val profiles = FilterProfiles.read(values)
    val active = FilterProfiles.active(values, profiles.size)
    var open by remember { mutableStateOf(false) }
    fun save(list: List<FilterProfile>, chosen: Int) = menu.save(FilterProfiles.changes(list, chosen))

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
                menu.askText(renameTitle, name) { typed ->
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
    menuButton(stringResource(R.string.filter_profile_new)) {
        save(profiles + FilterProfile(newName), profiles.size)
        open = true
    }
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

/** The filters of the open profile, [name]. [onChange] gets the settings that changed. */
@Composable
private fun profileFilters(name: String, profile: FilterProfile, onBack: () -> Unit, onChange: (Map<String, String?>) -> Unit) {
    Row(verticalAlignment = Alignment.CenterVertically) {
        IconButton(onClick = onBack) { Icon(Icons.AutoMirrored.Filled.ArrowBack, contentDescription = stringResource(R.string.action_back)) }
        Text(name, style = MaterialTheme.typography.titleMedium, maxLines = 1, overflow = TextOverflow.Ellipsis, modifier = Modifier.padding(start = 4.dp))
    }
    fun number(key: String) = profile.value(key).toIntOrNull() ?: FilterProfiles.DEFAULTS.getValue(key).toInt()
    val colors = ColorCorrectionValues(number("FILTER_RED"), number("FILTER_GREEN"), number("FILTER_BLUE"), number("FILTER_SATURATION"))
    gameColorCorrectionSettings(colors) {
        onChange(
            mapOf(
                "FILTER_RED" to it.red.toString(),
                "FILTER_GREEN" to it.green.toString(),
                "FILTER_BLUE" to it.blue.toString(),
                "FILTER_SATURATION" to it.saturation.toString(),
            ),
        )
    }
    Spacer(Modifier.height(8.dp))
    menuButton(stringResource(R.string.action_reset)) { onChange(FilterProfiles.DEFAULTS.keys.associateWith { null }) }
}
