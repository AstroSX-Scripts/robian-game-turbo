package com.yassernull.robiangameturbo.ui.activities.settings

import android.content.Context
import android.content.Intent
import android.net.Uri
import android.os.Bundle
import androidx.activity.ComponentActivity
import androidx.activity.compose.setContent
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Code
import androidx.compose.material.icons.filled.Favorite
import androidx.compose.material.icons.filled.Language
import androidx.compose.material.icons.filled.Palette
import androidx.compose.material3.Icon
import androidx.compose.material3.ListItem
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Switch
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.unit.dp
import com.yassernull.robiangameturbo.R
import com.yassernull.robiangameturbo.core.managers.LocaleManager
import com.yassernull.robiangameturbo.core.managers.ShizukuFileProxy
import com.yassernull.robiangameturbo.core.preferences.Preferences
import com.yassernull.robiangameturbo.ui.components.DISABLED_ALPHA
import com.yassernull.robiangameturbo.ui.components.DiagnosticText
import com.yassernull.robiangameturbo.ui.components.appDialog
import com.yassernull.robiangameturbo.ui.components.appScreen
import com.yassernull.robiangameturbo.ui.components.hookSwitches
import com.yassernull.robiangameturbo.ui.components.injectionNote
import com.yassernull.robiangameturbo.ui.components.repathLogButton
import com.yassernull.robiangameturbo.ui.components.sessionRecordingSwitches
import com.yassernull.robiangameturbo.ui.components.traceRulesSettings
import com.yassernull.robiangameturbo.ui.dialogs.languageName
import com.yassernull.robiangameturbo.ui.dialogs.languagePickerDialog
import com.yassernull.robiangameturbo.ui.dialogs.themeLabel
import com.yassernull.robiangameturbo.ui.dialogs.themePickerDialog
import com.yassernull.robiangameturbo.ui.theme.ThemeSetting
import com.yassernull.robiangameturbo.ui.theme.robianGameTurboTheme

class SettingsActivity : ComponentActivity() {
    private var currentLanguage = "en"
    override fun attachBaseContext(newBase: Context) {
        super.attachBaseContext(LocaleManager.wrap(newBase))
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        currentLanguage = Preferences.getLanguage(this)
        super.onCreate(savedInstanceState)
        setContent {
            robianGameTurboTheme {
                var language by remember { mutableStateOf(Preferences.getLanguage(this)) }
                var showLanguagePicker by remember { mutableStateOf(false) }
                var showThemePicker by remember { mutableStateOf(false) }
                val themeMode = ThemeSetting.mode(this)
                var showPathLog by remember { mutableStateOf(false) }
                var shizukuEnabled by remember { mutableStateOf(ShizukuFileProxy.isEnabled(this)) }
                var repathEnabled by remember { mutableStateOf(ShizukuFileProxy.isRepathEnabled(this)) }
                var pathLog by remember { mutableStateOf("") }
                appScreen(stringResource(R.string.menu_settings), onBack = ::finish) {
                    Text(stringResource(R.string.settings_appearance), style = MaterialTheme.typography.titleMedium, color = MaterialTheme.colorScheme.primary, modifier = Modifier.padding(vertical = 8.dp))
                    ListItem(
                        headlineContent = { Text(stringResource(R.string.settings_theme)) },
                        supportingContent = { Text(themeLabel(themeMode)) },
                        leadingContent = { Icon(Icons.Default.Palette, null) },
                        modifier = Modifier.clickable { showThemePicker = true },
                    )
                    ListItem(
                        headlineContent = { Text(stringResource(R.string.settings_language)) },
                        supportingContent = { Text(stringResource(languageName(language))) },
                        leadingContent = { Icon(Icons.Default.Language, null) },
                        modifier = Modifier.clickable { showLanguagePicker = true },
                    )
                    Text(stringResource(R.string.settings_shizuku_title), style = MaterialTheme.typography.titleMedium, color = MaterialTheme.colorScheme.primary, modifier = Modifier.padding(vertical = 8.dp))
                    ListItem(
                        headlineContent = { Text(stringResource(R.string.settings_shizuku_toggle)) },
                        supportingContent = { Text(stringResource(R.string.settings_shizuku_toggle_summary)) },
                        trailingContent = {
                            Switch(checked = shizukuEnabled, onCheckedChange = { enabled ->
                                shizukuEnabled = enabled
                                ShizukuFileProxy.setEnabled(this@SettingsActivity, enabled)
                                // Turning it on asks Shizuku for its permission, if it runs and has not given it.
                                if (enabled) ShizukuFileProxy.requestPermission()
                            })
                        },
                    )
                    // Shown with Shizuku off too, grayed, so the screen does not jump.
                    ListItem(
                        headlineContent = { Text(stringResource(R.string.settings_shizuku_repath)) },
                        supportingContent = { Text(stringResource(R.string.settings_shizuku_repath_summary)) },
                        trailingContent = {
                            Switch(checked = repathEnabled, enabled = shizukuEnabled, onCheckedChange = { enabled ->
                                repathEnabled = enabled
                                ShizukuFileProxy.setRepathEnabled(this@SettingsActivity, enabled)
                            })
                        },
                        modifier = Modifier.alpha(if (shizukuEnabled) 1f else DISABLED_ALPHA),
                    )
                    Text(stringResource(R.string.settings_logs_debug), style = MaterialTheme.typography.titleMedium, color = MaterialTheme.colorScheme.primary, modifier = Modifier.padding(vertical = 8.dp))
                    sessionRecordingSwitches()
                    repathLogButton { log ->
                        pathLog = log
                        showPathLog = true
                    }
                    injectionNote()
                    hookSwitches()
                    traceRulesSettings()
                    Spacer(Modifier.height(20.dp))
                    Text(stringResource(R.string.settings_section_about), style = MaterialTheme.typography.titleMedium, color = MaterialTheme.colorScheme.primary, modifier = Modifier.padding(vertical = 8.dp))
                    ListItem(headlineContent = { Text(stringResource(R.string.menu_source_code)) }, leadingContent = { Icon(Icons.Default.Code, null) }, modifier = Modifier.clickable { openUrl(R.string.url_source_code) })
                    ListItem(headlineContent = { Text(stringResource(R.string.menu_donate)) }, leadingContent = { Icon(Icons.Default.Favorite, null) }, modifier = Modifier.clickable { openUrl(R.string.url_donate) })
                }
                if (showLanguagePicker) {
                    languagePickerDialog(language, onLanguageSelected = { selected ->
                        language = selected
                        currentLanguage = selected
                        Preferences.saveLanguage(this, selected)
                        showLanguagePicker = false
                        recreate()
                    }, onDismiss = { showLanguagePicker = false })
                }
                if (showThemePicker) {
                    themePickerDialog(themeMode, onSelected = { selected ->
                        ThemeSetting.set(this, selected)
                        showThemePicker = false
                    }, onDismiss = { showThemePicker = false })
                }
                if (showPathLog) {
                    appDialog(
                        onDismissRequest = { showPathLog = false },
                        title = { Text(stringResource(R.string.settings_repath_log)) },
                        text = { DiagnosticText(pathLog.ifBlank { stringResource(R.string.settings_repath_log_empty) }) },
                        confirmButton = { TextButton(onClick = { showPathLog = false }) { Text(stringResource(R.string.action_close)) } },
                    )
                }
            }
        }
    }

    override fun onResume() {
        super.onResume()
        if (Preferences.getLanguage(this) != currentLanguage) recreate()
    }

    private fun openUrl(id: Int) {
        runCatching { startActivity(Intent(Intent.ACTION_VIEW, Uri.parse(getString(id)))) }
    }
}
