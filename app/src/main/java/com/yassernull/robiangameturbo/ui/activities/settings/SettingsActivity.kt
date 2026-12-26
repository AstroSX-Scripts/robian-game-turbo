package com.yassernull.robiangameturbo.ui.activities.settings

import android.content.Context
import android.content.Intent
import android.net.Uri
import android.os.Bundle
import androidx.activity.ComponentActivity
import androidx.activity.compose.setContent
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.WindowInsets
import androidx.compose.foundation.layout.WindowInsetsSides
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.only
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.systemBars
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.ArrowBack
import androidx.compose.material.icons.filled.Code
import androidx.compose.material.icons.filled.Favorite
import androidx.compose.material.icons.filled.FolderOpen
import androidx.compose.material.icons.filled.Language
import androidx.compose.material.icons.filled.Palette
import androidx.compose.material.icons.filled.Security
import androidx.compose.material3.Button
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.ListItem
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Scaffold
import androidx.compose.material3.Switch
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.material3.TopAppBar
import androidx.compose.runtime.LaunchedEffect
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
import com.yassernull.robiangameturbo.core.virtual.VirtualSessionLog
import com.yassernull.robiangameturbo.ui.components.DISABLED_ALPHA
import com.yassernull.robiangameturbo.ui.components.DiagnosticText
import com.yassernull.robiangameturbo.ui.components.appDialog
import com.yassernull.robiangameturbo.ui.components.traceRulesSettings
import com.yassernull.robiangameturbo.ui.dialogs.languageName
import com.yassernull.robiangameturbo.ui.dialogs.languagePickerDialog
import com.yassernull.robiangameturbo.ui.dialogs.themeLabel
import com.yassernull.robiangameturbo.ui.dialogs.themePickerDialog
import com.yassernull.robiangameturbo.ui.theme.ThemeSetting
import com.yassernull.robiangameturbo.ui.theme.robianGameTurboTheme
import top.niunaijun.blackbox.core.HookSwitch

// The parts Logs & debug can turn off, with their names and what each does.
private val injectionParts = listOf(
    Triple(HookSwitch.Part.NATIVE_HOOKS, R.string.settings_native_hooks, R.string.settings_native_hooks_summary),
    Triple(HookSwitch.Part.JAVA_HOOKS, R.string.settings_java_hooks, R.string.settings_java_hooks_summary),
    Triple(HookSwitch.Part.GAME_SETTINGS, R.string.settings_game_settings, R.string.settings_game_settings_summary),
    Triple(HookSwitch.Part.LOG_COPY, R.string.settings_log_copy, R.string.settings_log_copy_summary),
    Triple(HookSwitch.Part.CRASH_CAPTURE, R.string.settings_crash_capture, R.string.settings_crash_capture_summary),
)

@OptIn(ExperimentalMaterial3Api::class)
class SettingsActivity : ComponentActivity() {
    private var currentLanguage = "en"
    private var refreshShizukuStatus: (() -> Unit)? = null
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
                var shizuku by remember { mutableStateOf(shizukuState()) }
                var shizukuEnabled by remember { mutableStateOf(ShizukuFileProxy.isEnabled(this)) }
                var repatchEnabled by remember { mutableStateOf(ShizukuFileProxy.isRepatchEnabled(this)) }
                var partsOff by remember { mutableStateOf(HookSwitch.Part.entries.filter(HookSwitch::isOff).toSet()) }
                var logsEnabled by remember { mutableStateOf(VirtualSessionLog.isLogsEnabled(this)) }
                var pathLog by remember { mutableStateOf("") }
                LaunchedEffect(Unit) { refreshShizukuStatus = { shizuku = shizukuState() } }
                // Edge to edge like the home screen: clear of the system bars only, not
                // of a camera cutout, so the settings take the whole width.
                Scaffold(contentWindowInsets = WindowInsets.systemBars, topBar = {
                    TopAppBar(
                        title = { Text(stringResource(R.string.menu_settings)) },
                        navigationIcon = { IconButton(onClick = { finish() }) { Icon(Icons.AutoMirrored.Filled.ArrowBack, stringResource(R.string.action_back)) } },
                        windowInsets = WindowInsets.systemBars.only(WindowInsetsSides.Top + WindowInsetsSides.Horizontal),
                    )
                }) { padding ->
                    Column(Modifier.fillMaxSize().padding(padding).verticalScroll(rememberScrollState()).padding(16.dp)) {
                        Text(stringResource(R.string.settings_appearance), style = MaterialTheme.typography.titleMedium, modifier = Modifier.padding(vertical = 8.dp))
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
                        Text(stringResource(R.string.settings_shizuku_title), style = MaterialTheme.typography.titleMedium, modifier = Modifier.padding(vertical = 8.dp))
                        ListItem(
                            headlineContent = { Text(stringResource(R.string.settings_shizuku_toggle)) },
                            supportingContent = { Text(stringResource(R.string.settings_shizuku_toggle_summary)) },
                            trailingContent = {
                                Switch(checked = shizukuEnabled, onCheckedChange = { enabled ->
                                    shizukuEnabled = enabled
                                    ShizukuFileProxy.setEnabled(this@SettingsActivity, enabled)
                                })
                            },
                        )
                        // Shown with Shizuku off too, grayed, so the screen does not jump.
                        ListItem(
                            headlineContent = { Text(stringResource(R.string.settings_shizuku_repatch)) },
                            supportingContent = { Text(stringResource(R.string.settings_shizuku_repatch_summary)) },
                            trailingContent = {
                                Switch(checked = repatchEnabled, enabled = shizukuEnabled, onCheckedChange = { enabled ->
                                    repatchEnabled = enabled
                                    ShizukuFileProxy.setRepatchEnabled(this@SettingsActivity, enabled)
                                })
                            },
                            modifier = Modifier.alpha(if (shizukuEnabled) 1f else DISABLED_ALPHA),
                        )
                        ListItem(
                            headlineContent = { Text(stringResource(R.string.settings_shizuku_permission)) },
                            supportingContent = { Text(stringResource(R.string.settings_shizuku_permission_summary)) },
                            leadingContent = { Icon(Icons.Default.Security, null) },
                            trailingContent = {
                                // The button says where the permission stands; it asks only when Shizuku runs.
                                Button(
                                    enabled = shizukuEnabled && shizuku == ShizukuState.MISSING,
                                    onClick = {
                                        ShizukuFileProxy.requestPermission { runOnUiThread { shizuku = shizukuState() } }
                                    },
                                ) {
                                    Text(
                                        stringResource(
                                            when (shizuku) {
                                                ShizukuState.GRANTED -> R.string.settings_shizuku_granted
                                                ShizukuState.MISSING -> R.string.settings_shizuku_grant
                                                ShizukuState.STOPPED -> R.string.settings_shizuku_stopped
                                            },
                                        ),
                                    )
                                }
                            },
                            modifier = Modifier.alpha(if (shizukuEnabled) 1f else DISABLED_ALPHA),
                        )
                        Text(stringResource(R.string.settings_logs_debug), style = MaterialTheme.typography.titleMedium, modifier = Modifier.padding(vertical = 8.dp))
                        ListItem(
                            headlineContent = { Text(stringResource(R.string.settings_session_logs)) },
                            supportingContent = { Text(stringResource(R.string.settings_session_logs_summary)) },
                            trailingContent = {
                                Switch(checked = logsEnabled, onCheckedChange = { enabled ->
                                    VirtualSessionLog.setLogsEnabled(this@SettingsActivity, enabled)
                                    logsEnabled = enabled
                                })
                            },
                        )
                        ListItem(
                            headlineContent = { Text(stringResource(R.string.settings_repatch_log)) },
                            supportingContent = { Text(stringResource(R.string.settings_repatch_log_summary)) },
                            leadingContent = { Icon(Icons.Default.FolderOpen, null) },
                            modifier = Modifier.clickable {
                                pathLog = VirtualSessionLog.readPathRedirectLog(this@SettingsActivity)
                                showPathLog = true
                            },
                        )
                        // What a game gets injected, part by part: turn one off at a time to
                        // find which one a crash comes from.
                        Text(
                            stringResource(R.string.settings_injection_summary),
                            style = MaterialTheme.typography.bodyMedium,
                            color = MaterialTheme.colorScheme.onSurfaceVariant,
                            modifier = Modifier.padding(horizontal = 16.dp, vertical = 8.dp),
                        )
                        for ((part, title, summary) in injectionParts) {
                            ListItem(
                                headlineContent = { Text(stringResource(title)) },
                                supportingContent = { Text(stringResource(summary)) },
                                trailingContent = {
                                    Switch(checked = part !in partsOff, onCheckedChange = { on ->
                                        partsOff = if (setPartOff(part, !on)) partsOff + part else partsOff - part
                                    })
                                },
                            )
                        }
                        traceRulesSettings()
                        Spacer(Modifier.height(20.dp))
                        Text(stringResource(R.string.settings_section_about), style = MaterialTheme.typography.titleMedium, modifier = Modifier.padding(vertical = 8.dp))
                        ListItem(headlineContent = { Text(stringResource(R.string.menu_source_code)) }, leadingContent = { Icon(Icons.Default.Code, null) }, modifier = Modifier.clickable { openUrl(R.string.url_source_code) })
                        ListItem(headlineContent = { Text(stringResource(R.string.menu_donate)) }, leadingContent = { Icon(Icons.Default.Favorite, null) }, modifier = Modifier.clickable { openUrl(R.string.url_donate) })
                    }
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
                        title = { Text(stringResource(R.string.settings_repatch_log)) },
                        text = { DiagnosticText(pathLog.ifBlank { stringResource(R.string.settings_repatch_log_empty) }) },
                        confirmButton = { TextButton(onClick = { showPathLog = false }) { Text(stringResource(R.string.action_close)) } },
                    )
                }
            }
        }
    }

    override fun onResume() {
        super.onResume()
        refreshShizukuStatus?.invoke()
        if (Preferences.getLanguage(this) != currentLanguage) recreate()
    }

    private fun openUrl(id: Int) {
        runCatching { startActivity(Intent(Intent.ACTION_VIEW, Uri.parse(getString(id)))) }
    }

    /** Writes or removes the flag guests read at start; returns whether the part is off now on disk. */
    private fun setPartOff(part: HookSwitch.Part, off: Boolean): Boolean {
        val flag = HookSwitch.flagFile(filesDir, part)
        runCatching {
            if (off) {
                flag.parentFile?.mkdirs()
                flag.writeText("1")
            } else {
                flag.delete()
            }
        }
        return flag.isFile
    }

    private enum class ShizukuState { STOPPED, MISSING, GRANTED }

    private fun shizukuState(): ShizukuState = when {
        !ShizukuFileProxy.isAvailable() -> ShizukuState.STOPPED
        ShizukuFileProxy.hasPermission() -> ShizukuState.GRANTED
        else -> ShizukuState.MISSING
    }
}
