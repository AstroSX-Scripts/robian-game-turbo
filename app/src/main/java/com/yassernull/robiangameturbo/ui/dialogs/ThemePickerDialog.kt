package com.yassernull.robiangameturbo.ui.dialogs

import androidx.compose.runtime.Composable
import androidx.compose.ui.res.stringResource
import com.yassernull.robiangameturbo.R
import com.yassernull.robiangameturbo.ui.theme.ThemeSetting

@Composable
fun themeLabel(mode: String): String = stringResource(
    when (mode) {
        ThemeSetting.LIGHT -> R.string.theme_light
        ThemeSetting.DARK -> R.string.theme_dark
        ThemeSetting.BLACK -> R.string.theme_black
        else -> R.string.theme_system
    },
)

@Composable
fun themePickerDialog(
    selected: String,
    onSelected: (String) -> Unit,
    onDismiss: () -> Unit,
) {
    choicePickerDialog(
        title = stringResource(R.string.settings_theme),
        options = ThemeSetting.modes.map { it to themeLabel(it) },
        selected = selected,
        onSelected = onSelected,
        onDismiss = onDismiss,
    )
}
