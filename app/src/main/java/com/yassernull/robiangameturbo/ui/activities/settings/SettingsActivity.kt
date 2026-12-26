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
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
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
import androidx.compose.material3.AlertDialog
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
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.unit.dp
import com.yassernull.robiangameturbo.R
import com.yassernull.robiangameturbo.core.managers.LocaleManager
import com.yassernull.robiangameturbo.core.managers.ShizukuFileProxy
import com.yassernull.robiangameturbo.core.preferences.Preferences
import com.yassernull.robiangameturbo.core.virtual.VirtualMode
import com.yassernull.robiangameturbo.core.virtual.VirtualSessionLog
import com.yassernull.robiangameturbo.ui.components.DiagnosticText
import com.yassernull.robiangameturbo.ui.components.traceRulesSettings
import com.yassernull.robiangameturbo.ui.dialogs.languageName
import com.yassernull.robiangameturbo.ui.dialogs.languagePickerDialog
import com.yassernull.robiangameturbo.ui.dialogs.themeLabel
import com.yassernull.robiangameturbo.ui.dialogs.themePickerDialog
import com.yassernull.robiangameturbo.ui.theme.ThemeSetting
import com.yassernull.robiangameturbo.ui.theme.robianGameTurboTheme
import top.niunaijun.blackbox.core.HookSwitch

@OptIn(ExperimentalMaterial3Api::class)
class SettingsActivity : ComponentActivity() {
    private var currentLanguage = "en"
    private var currentVirtualMode = false
    private var refreshShizukuStatus: (() -> Unit)? = null
    override fun attachBaseContext(newBase: Context) {
        super.attachBaseContext(LocaleManager.wrap(newBase))
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        currentLanguage = Preferences.getLanguage(this)
        currentVirtualMode = VirtualMode.isOn(this)
        super.onCreate(savedInstanceState)
        setContent {
            robianGameTurboTheme {
                var language by remember { mutableStateOf(Preferences.getLanguage(this)) }
                var virtualMode by remember { mutableStateOf(currentVirtualMode) }
                val moduleFound = remember { VirtualMode.isModulePresent(this) }
                var showLanguagePicker by remember { mutableStateOf(false) }
                var showThemePicker by remember { mutableStateOf(false) }
                val themeMode = ThemeSetting.mode(this)
                var showPathLog by remember { mutableStateOf(false) }
                var shizukuStatus by remember { mutableStateOf(shizukuStatus()) }
                var shizukuEnabled by remember { mutableStateOf(ShizukuFileProxy.isEnabled(this)) }
                var repatchEnabled by remember { mutableStateOf(ShizukuFileProxy.isRepatchEnabled(this)) }
                var hooksDisabled by remember { mutableStateOf(HookSwitch.isDisabled()) }
                var logsEnabled by remember { mutableStateOf(VirtualSessionLog.isLogsEnabled(this)) }
                var pathLog by remember { mutableStateOf("") }
                LaunchedEffect(Unit) { refreshShizukuStatus = { shizukuStatus = shizukuStatus() } }
                Scaffold(topBar = {
                    TopAppBar(
                        title = { Text(stringResource(R.string.menu_settings)) },
                        navigationIcon = { IconButton(onClick = { finish() }) { Icon(Icons.AutoMirrored.Filled.ArrowBack, stringResource(R.string.action_back)) } },
                    )
                }) { padding ->
                    Column(Modifier.fillMaxSize().padding(padding).verticalScroll(rememberScrollState()).padding(16.dp)) {
                        Text(stringResource(R.string.virtual_mode_title), style = MaterialTheme.typography.titleMedium, modifier = Modifier.padding(vertical = 8.dp))
                        ListItem(
                            headlineContent = { Text(stringResource(R.string.virtual_mode_title)) },
                            supportingContent = {
                                Text(stringResource(if (moduleFound) R.string.virtual_mode_summary else R.string.virtual_mode_locked))
                            },
                            trailingContent = {
                                // Without the root module, virtual mode stays on and its switch is gray.
                                Switch(checked = virtualMode, enabled = moduleFound, onCheckedChange = { enabled ->
                                    virtualMode = enabled
                                    currentVirtualMode = enabled
                                    VirtualMode.setEnabled(this@SettingsActivity, enabled)
                                })
                            },
                        )
                        Text(stringResource(R.string.settings_shizuku_title), style = MaterialTheme.typography.titleMedium, modifier = Modifier.padding(vertical = 8.dp))
                        ListItem(
                            headlineContent = { Text(stringResource(R.string.settings_shizuku_toggle)) },
                            supportingContent = {
                                Text(
                                    stringResource(
                                        if (shizukuEnabled) {
                                            R.string.settings_shizuku_toggle_on
                                        } else {
                                            R.string.settings_shizuku_toggle_off
                                        },
                                    ),
                                )
                            },
                            trailingContent = {
                                Switch(checked = shizukuEnabled, onCheckedChange = { enabled ->
                                    shizukuEnabled = enabled
                                    ShizukuFileProxy.setEnabled(this@SettingsActivity, enabled)
                                })
                            },
                        )
                        if (shizukuEnabled) {
                            ListItem(
                                headlineContent = { Text(stringResource(R.string.settings_shizuku_repatch)) },
                                supportingContent = {
                                    Text(
                                        stringResource(
                                            if (repatchEnabled) {
                                                R.string.settings_shizuku_repatch_on
                                            } else {
                                                R.string.settings_shizuku_repatch_off
                                            },
                                        ),
                                    )
                                },
                                trailingContent = {
                                    Switch(checked = repatchEnabled, onCheckedChange = { enabled ->
                                        repatchEnabled = enabled
                                        ShizukuFileProxy.setRepatchEnabled(this@SettingsActivity, enabled)
                                    })
                                },
                            )
                            ListItem(
                                headlineContent = { Text(stringResource(R.string.settings_shizuku_title)) },
                                supportingContent = { Text(shizukuStatus) },
                                leadingContent = { Icon(Icons.Default.Security, null) },
                                trailingContent = {
                                    Button(onClick = {
                                        if (!ShizukuFileProxy.isAvailable()) {
                                            openShizukuManager()
                                        } else if (ShizukuFileProxy.hasPermission()) {
                                            shizukuStatus = shizukuStatus()
                                        } else {
                                            ShizukuFileProxy.requestPermission { granted ->
                                                runOnUiThread {
                                                    shizukuStatus = shizukuStatus()
                                                    if (!granted) shizukuStatus = getString(R.string.settings_shizuku_denied)
                                                }
                                            }
                                        }
                                    }) {
                                        Text(
                                            stringResource(
                                                if (ShizukuFileProxy.hasPermission()) {
                                                    R.string.settings_shizuku_ready
                                                } else if (ShizukuFileProxy.isAvailable()) {
                                                    R.string.settings_shizuku_grant
                                                } else {
                                                    R.string.settings_shizuku_open
                                                },
                                            ),
                                        )
                                    }
                                },
                            )
                        }
                        ListItem(
                            headlineContent = { Text(stringResource(R.string.settings_path_log_title)) },
                            supportingContent = { Text(stringResource(R.string.settings_path_log_summary)) },
                            leadingContent = { Icon(Icons.Default.FolderOpen, null) },
                            modifier = Modifier.clickable {
                                pathLog = VirtualSessionLog.readPathRedirectLog(this@SettingsActivity)
                                showPathLog = true
                            },
                        )
                        Text(stringResource(R.string.settings_diagnostics_title), style = MaterialTheme.typography.titleMedium, modifier = Modifier.padding(vertical = 8.dp))
                        ListItem(
                            headlineContent = { Text(stringResource(R.string.settings_disable_hooks)) },
                            supportingContent = {
                                Text(
                                    stringResource(
                                        if (hooksDisabled) {
                                            R.string.settings_disable_hooks_on
                                        } else {
                                            R.string.settings_disable_hooks_off
                                        },
                                    ),
                                )
                            },
                            trailingContent = {
                                Switch(checked = hooksDisabled, onCheckedChange = { disabled ->
                                    hooksDisabled = setHooksDisabled(disabled)
                                })
                            },
                        )
                        ListItem(
                            headlineContent = { Text(stringResource(R.string.settings_logs)) },
                            supportingContent = {
                                Text(stringResource(if (logsEnabled) R.string.settings_logs_on else R.string.settings_logs_off))
                            },
                            trailingContent = {
                                Switch(checked = logsEnabled, onCheckedChange = { enabled ->
                                    VirtualSessionLog.setLogsEnabled(this@SettingsActivity, enabled)
                                    logsEnabled = enabled
                                })
                            },
                        )
                        traceRulesSettings()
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
                        Spacer(Modifier.height(20.dp))
                        Text(stringResource(R.string.settings_section_about), style = MaterialTheme.typography.titleMedium, modifier = Modifier.padding(vertical = 8.dp))
                        ListItem(headlineContent = { Text(stringResource(R.string.app_name)) })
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
                    AlertDialog(
                        containerColor = MaterialTheme.colorScheme.surface,
                        onDismissRequest = { showPathLog = false },
                        title = { Text(stringResource(R.string.settings_path_log_title)) },
                        text = { DiagnosticText(pathLog.ifBlank { stringResource(R.string.settings_path_log_empty) }) },
                        confirmButton = { TextButton(onClick = { showPathLog = false }) { Text(stringResource(R.string.action_close)) } },
                    )
                }
            }
        }
    }

    override fun onResume() {
        super.onResume()
        refreshShizukuStatus?.invoke()
        val virtualMode = VirtualMode.isOn(this)
        if (Preferences.getLanguage(this) != currentLanguage || virtualMode != currentVirtualMode) recreate()
    }

    private fun openUrl(id: Int) {
        runCatching { startActivity(Intent(Intent.ACTION_VIEW, Uri.parse(getString(id)))) }
    }

    /** Writes or removes the flag guests read at start; returns the state now on disk. */
    private fun setHooksDisabled(disabled: Boolean): Boolean {
        val flag = HookSwitch.flagFile(filesDir)
        runCatching {
            if (disabled) {
                flag.parentFile?.mkdirs()
                flag.writeText("1")
            } else {
                flag.delete()
            }
        }
        return flag.isFile
    }

    private fun shizukuStatus(): String = when {
        !ShizukuFileProxy.isAvailable() -> getString(R.string.settings_shizuku_not_running)
        ShizukuFileProxy.hasPermission() -> getString(R.string.settings_shizuku_permission_granted)
        else -> getString(R.string.settings_shizuku_permission_missing)
    }

    private fun openShizukuManager() {
        val intent = packageManager.getLaunchIntentForPackage("moe.shizuku.privileged.api")
        if (intent != null) runCatching { startActivity(intent) }
    }
}
