package com.yassernull.nullgameturbo.ui.activities

import android.content.ClipData
import android.content.ClipboardManager
import android.content.Context
import android.content.Intent
import android.content.pm.ApplicationInfo
import android.graphics.Point
import android.graphics.drawable.Drawable
import android.net.Uri
import android.os.Build
import android.os.Bundle
import android.view.Display
import android.view.WindowManager
import androidx.activity.ComponentActivity
import androidx.activity.compose.BackHandler
import androidx.activity.compose.setContent
import androidx.compose.animation.AnimatedVisibility
import androidx.compose.animation.expandVertically
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.animation.shrinkVertically
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.wrapContentSize
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.BasicTextField
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.ArrowBack
import androidx.compose.material.icons.filled.ArrowDropDown
import androidx.compose.material.icons.filled.Code
import androidx.compose.material.icons.filled.Delete
import androidx.compose.material.icons.filled.Edit
import androidx.compose.material.icons.filled.Favorite
import androidx.compose.material.icons.filled.MoreVert
import androidx.compose.material.icons.filled.PlayArrow
import androidx.compose.material.icons.filled.Refresh
import androidx.compose.material.icons.filled.Search
import androidx.compose.material.icons.filled.Settings
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.Button
import androidx.compose.material3.Checkbox
import androidx.compose.material3.DropdownMenu
import androidx.compose.material3.DropdownMenuItem
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.LocalMinimumInteractiveComponentSize
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Scaffold
import androidx.compose.material3.Surface
import androidx.compose.material3.Switch
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.material3.TopAppBar
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.graphics.SolidColor
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import androidx.compose.ui.window.Dialog
import androidx.compose.ui.window.DialogProperties
import androidx.core.graphics.drawable.toBitmap
import com.yassernull.nullgameturbo.R
import com.yassernull.nullgameturbo.core.Preferences
import com.yassernull.nullgameturbo.core.Upscaler
import com.yassernull.nullgameturbo.core.VirtualAppLauncher
import com.yassernull.nullgameturbo.core.VirtualCpuInfo
import com.yassernull.nullgameturbo.core.VirtualMode
import com.yassernull.nullgameturbo.core.VirtualPermissionGate
import com.yassernull.nullgameturbo.core.VirtualSessionLog
import com.yassernull.nullgameturbo.core.shareVirtualDiagnostics
import com.yassernull.nullgameturbo.service.showFloatingControlsFor
import com.yassernull.nullgameturbo.ui.components.DiagnosticText
import com.yassernull.nullgameturbo.ui.components.fpsCounterSettings
import com.yassernull.nullgameturbo.ui.components.frameBlendingSettings
import com.yassernull.nullgameturbo.ui.components.frameGenerationSettings
import com.yassernull.nullgameturbo.ui.components.gameFpsSlider
import com.yassernull.nullgameturbo.ui.components.motionBlurSettings
import com.yassernull.nullgameturbo.ui.components.msCounterSettings
import com.yassernull.nullgameturbo.ui.components.resolutionReduced
import com.yassernull.nullgameturbo.ui.components.resolutionSlider
import com.yassernull.nullgameturbo.ui.components.screenFpsSlider
import com.yassernull.nullgameturbo.ui.components.textureQualitySettings
import com.yassernull.nullgameturbo.ui.components.touchSensitivitySettings
import com.yassernull.nullgameturbo.ui.components.upscalerSettings
import com.yassernull.nullgameturbo.ui.components.virtualCrashDialog
import com.yassernull.nullgameturbo.ui.dialogs.startupPermissionDialogs
import com.yassernull.nullgameturbo.ui.home.HomeGame
import com.yassernull.nullgameturbo.ui.home.appEntrance
import com.yassernull.nullgameturbo.ui.home.gameHome
import com.yassernull.nullgameturbo.ui.theme.nullGameTurboTheme
import com.yassernull.nullgameturbo.utils.LocaleHelper
import com.yassernull.nullgameturbo.utils.applyStatusBarColor
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import org.json.JSONObject
import java.io.File
import java.util.Locale
import java.util.Properties

private data class InstalledApp(val packageName: String, val label: String, val icon: Drawable, val system: Boolean)

class MainActivity : ComponentActivity() {
    private lateinit var virtualPermissionGate: VirtualPermissionGate
    private var pendingVirtualCrash by mutableStateOf<String?>(null)
    private var currentLanguage = "en"
    private var currentVirtualMode = false

    override fun attachBaseContext(newBase: Context) {
        super.attachBaseContext(LocaleHelper.wrap(newBase))
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        currentLanguage = Preferences.getSettings(this).language
        currentVirtualMode = VirtualMode.isOn(this)
        super.onCreate(savedInstanceState)
        virtualPermissionGate = VirtualPermissionGate(this)
        // Virtual mode follows the root module: always on without it, turned off once it shows up.
        Thread {
            if (VirtualMode.refreshModuleState(applicationContext)) runOnUiThread { if (!isDestroyed) recreate() }
        }.start()
        setContent {
            nullGameTurboTheme {
                applyStatusBarColor(MaterialTheme.colorScheme.surface)
                appEntrance { entered ->
                    mainScreen(
                        onSettings = { startActivity(Intent(this, SettingsActivity::class.java)) },
                        onVirtualApps = { startActivity(Intent(this, VirtualAppsActivity::class.java)) },
                        onLaunchVirtualApp = { packageName, onReady, onError ->
                            virtualPermissionGate.request(packageName, onReady, onError)
                        },
                        onShareDiagnostics = { shareVirtualDiagnostics(this) },
                        onExit = { finishAndRemoveTask() },
                    )
                    // Once the home screen is in, ask for the permissions the app still needs.
                    startupPermissionDialogs(ready = entered)
                }
                pendingVirtualCrash?.let { report ->
                    virtualCrashDialog(
                        report = report,
                        onCopy = {
                            val clipboard = getSystemService(Context.CLIPBOARD_SERVICE) as ClipboardManager
                            clipboard.setPrimaryClip(ClipData.newPlainText("Virtual crash diagnostics", report))
                        },
                        onShare = { shareVirtualDiagnostics(this) },
                        onDismiss = {
                            VirtualSessionLog.markCrashShown(applicationContext)
                            pendingVirtualCrash = null
                        },
                    )
                }
            }
        }
    }

    override fun onResume() {
        super.onResume()
        val virtualMode = VirtualMode.isOn(this)
        if (Preferences.getSettings(this).language != currentLanguage || virtualMode != currentVirtualMode) {
            recreate()
            return
        }
        Thread {
            repeat(4) { attempt ->
                if (attempt > 0) Thread.sleep(500)
                val report = runCatching { VirtualSessionLog.pendingCrash(applicationContext) }.getOrNull()
                if (report != null) {
                    runOnUiThread { if (!isDestroyed) pendingVirtualCrash = report }
                    return@Thread
                }
            }
        }.start()
    }
}

@OptIn(ExperimentalMaterial3Api::class)
@Composable
private fun mainScreen(
    onSettings: () -> Unit,
    onVirtualApps: () -> Unit,
    onLaunchVirtualApp: (String, () -> Unit, (String) -> Unit) -> Unit,
    onShareDiagnostics: () -> Unit,
    onExit: () -> Unit,
) {
    val context = LocalContext.current
    val prefs = remember { context.getSharedPreferences("null_game_turbo", Context.MODE_PRIVATE) }
    var selected by remember { mutableStateOf(prefs.getStringSet("selected_apps", emptySet()).orEmpty().toSet()) }
    var activePackage by remember {
        val saved = prefs.getString("active_package", null)
        mutableStateOf(saved?.takeIf { it in selected } ?: selected.sorted().firstOrNull())
    }
    val scope = rememberCoroutineScope()
    var showPicker by remember { mutableStateOf(false) }
    var virtualAppStarting by remember { mutableStateOf(false) }
    var virtualAppError by remember { mutableStateOf<String?>(null) }
    var sessionLog by remember { mutableStateOf<String?>(null) }
    val virtualMode = VirtualMode.isOn(context)
    var menuOpen by remember { mutableStateOf(false) }
    var pending by remember { mutableStateOf(emptySet<String>()) }
    var appSearch by remember { mutableStateOf("") }
    // System apps stay out of the app picker unless turned on in its menu.
    var showSystemApps by remember { mutableStateOf(false) }
    val apps = remember { loadApps(context) }
    val gpuConfigOptions = remember { loadGpuConfigOptions(context) }
    // Profiles saved by older versions have a CPU model but no cpuinfo_<package>.
    LaunchedEffect(selected) {
        val packages = selected.toList()
        Thread { packages.forEach { ensureCpuInfoFile(context, it, gpuConfigOptions.cpuModels) } }.start()
    }
    var gpuOptions by remember { mutableStateOf(emptyList<String>()) }
    val activeApp = apps.firstOrNull { it.packageName == activePackage && it.packageName in selected }
    var gpuMenuOpen by remember { mutableStateOf(false) }
    var gpuName by remember(activePackage, virtualMode) {
        mutableStateOf(
            activePackage?.let { packageName ->
                readAppConfig(context, packageName).getProperty("GPU_NAME", "Default").let { value ->
                    when {
                        value.equals("custom", true) -> prefs.getString("gpu_custom_name_$packageName", "Custom") ?: "Custom"
                        value.equals("default", true) -> "Default"
                        else -> value
                    }
                }
            } ?: prefs.getString("virtual_gpu_name", "Default") ?: "Default",
        )
    }
    var enabled by remember(activePackage) {
        mutableStateOf(activePackage?.let { readAppConfig(context, it).getProperty("ENABLED", "false").toBoolean() } ?: false)
    }
    var settingValues by remember(activePackage) {
        mutableStateOf<Map<String, String>>(
            activePackage?.let { packageName ->
                val properties = readAppConfig(context, packageName)
                properties.stringPropertyNames().associateWith { properties.getProperty(it) }
            } ?: emptyMap(),
        )
    }
    fun saveSetting(key: String, value: String) {
        settingValues = settingValues + (key to value)
        if (key == "GPU_NAME" && virtualMode) {
            prefs.edit().putString("virtual_gpu_name", value).apply()
        }
        activePackage?.let { writeAppConfig(context, it, enabled, mapOf(key to value)) }
    }
    fun saveBooleanOverride(key: String, value: String) {
        saveSetting(
            key,
            when (value) {
                "On" -> "true"
                "Off" -> "false"
                else -> "Default"
            },
        )
    }
    fun saveDeviceModule(props: Map<String, String>) {
        settingValues = settingValues.filterKeys { !it.startsWith("prop>") || it == "prop>ro.soc.model" || it == "prop>ro.soc.manufacturer" }.filterKeys { it != "DEVICE_MODULE" } + props.mapKeys { "prop>${it.key}" }
        activePackage?.let { writeDeviceModuleConfig(context, it, enabled, props) }
    }
    fun saveCpuModel(socModel: String?, socManufacturer: String?, cpuInfo: String) {
        settingValues = if (socModel.isNullOrBlank()) {
            settingValues - "prop>ro.soc.model" - "prop>ro.soc.manufacturer"
        } else {
            settingValues + ("prop>ro.soc.model" to socModel) + ("prop>ro.soc.manufacturer" to socManufacturer.orEmpty())
        }
        activePackage?.let { writeCpuModelConfig(context, it, enabled, socModel, socManufacturer, cpuInfo) }
    }
    fun launchGame(packageName: String) {
        virtualAppError = null
        if (!virtualMode) {
            // With the Magisk module the game runs on its own; its profile applies when it starts.
            val intent = context.packageManager.getLaunchIntentForPackage(packageName)
            if (intent == null) {
                virtualAppError = context.getString(R.string.home_cannot_launch)
                return
            }
            // The floating icon needs the permission to draw over other apps. Without
            // it, open that setting first; Play opens the game once it is allowed.
            if (Build.VERSION.SDK_INT >= 23 && !android.provider.Settings.canDrawOverlays(context)) {
                runCatching {
                    context.startActivity(Intent(android.provider.Settings.ACTION_MANAGE_OVERLAY_PERMISSION, Uri.parse("package:${context.packageName}")))
                }
                return
            }
            runCatching { context.startActivity(intent) }
                .onSuccess { showFloatingControlsFor(context, packageName) }
                .onFailure { virtualAppError = it.message ?: it.javaClass.simpleName }
            return
        }
        virtualAppStarting = true
        onLaunchVirtualApp(packageName, {
            scope.launch {
                val result = withContext(Dispatchers.IO) {
                    runCatching { VirtualAppLauncher.launch(packageName) }
                }
                virtualAppStarting = false
                virtualAppError = result.exceptionOrNull()?.let { it.message ?: it.javaClass.simpleName }
            }
        }, { message ->
            virtualAppStarting = false
            virtualAppError = message
        })
    }
    var showCustomDialog by remember { mutableStateOf(false) }
    var previousGpuName by remember { mutableStateOf("Default") }
    var customGpuName by remember(activePackage) { mutableStateOf("") }
    var advancedGpuSettings by remember(activePackage) { mutableStateOf(false) }
    var showCustomVendorDialog by remember { mutableStateOf(false) }
    var customVendorDraft by remember(activePackage) { mutableStateOf("") }
    var showCustomDeviceDialog by remember { mutableStateOf(false) }
    var customDeviceValues by remember(activePackage) { mutableStateOf(emptyMap<String, String>()) }
    var showCustomCpuDialog by remember { mutableStateOf(false) }
    var customCpuModel by remember(activePackage) { mutableStateOf("") }
    var customCpuManufacturer by remember(activePackage) { mutableStateOf("") }
    var customCpuInfo by remember(activePackage) { mutableStateOf("") }
    val cpuTuningOptions = remember { loadCpuTuningOptions() }
    val screenOptions = remember { loadScreenOptions(context) }
    var screenCustomField by remember { mutableStateOf<String?>(null) }
    var screenCustomDraft by remember { mutableStateOf("") }
    var showScreenModesDialog by remember { mutableStateOf(false) }
    var screenModesDraft by remember { mutableStateOf(emptyList<ScreenModeParts>()) }
    var screenModeToDelete by remember { mutableStateOf<Int?>(null) }

    sessionLog?.let { log ->
        AlertDialog(
            onDismissRequest = { sessionLog = null },
            title = { Text(stringResource(R.string.virtual_session_log)) },
            text = { DiagnosticText(log.ifBlank { stringResource(R.string.session_log_empty) }) },
            confirmButton = {
                TextButton(onClick = {
                    val clipboard = context.getSystemService(Context.CLIPBOARD_SERVICE) as ClipboardManager
                    clipboard.setPrimaryClip(ClipData.newPlainText("Virtual session log", log))
                }) { Text(stringResource(R.string.virtual_crash_copy)) }
            },
            dismissButton = {
                Row {
                    TextButton(onClick = onShareDiagnostics) { Text(stringResource(R.string.virtual_crash_share)) }
                    TextButton(onClick = { sessionLog = null }) { Text(stringResource(R.string.virtual_crash_close)) }
                }
            },
        )
    }

    val homeGames = remember(selected, apps) {
        apps.filter { it.packageName in selected }
            .map { HomeGame(it.packageName, it.label, it.icon.toBitmap(192, 192).asImageBitmap()) }
    }
    var showGameSettings by rememberSaveable { mutableStateOf(false) }
    // Game settings opened with no game selected: every game setting is shown locked.
    var settingsWithoutGame by rememberSaveable { mutableStateOf(false) }
    BackHandler(enabled = showGameSettings) { showGameSettings = false }

    if (!showGameSettings) {
        gameHome(
            games = homeGames,
            activePackage = activePackage,
            starting = virtualAppStarting,
            error = virtualAppError,
            onActiveChange = { packageName ->
                if (packageName != activePackage) {
                    activePackage = packageName
                    virtualAppError = null
                    prefs.edit().putString("active_package", packageName).apply()
                }
            },
            onPlay = { launchGame(it) },
            onGameSettings = { packageName ->
                if (packageName != null) {
                    activePackage = packageName
                    prefs.edit().putString("active_package", packageName).apply()
                }
                settingsWithoutGame = packageName == null
                showGameSettings = true
            },
            onAddGames = {
                pending = selected
                appSearch = ""
                showPicker = true
            },
            onExit = onExit,
            onTestScreen = { context.startActivity(Intent(context, FrameGenTestActivity::class.java)) },
        )
    } else {
        // Without a selected game the game settings are shown grayed and cannot be
        // changed; the app's own settings in the menu stay available.
        val settingsLocked = settingsWithoutGame || activeApp == null
        val shownApp = activeApp.takeUnless { settingsLocked }
        Scaffold(topBar = {
            TopAppBar(
                title = {
                    Row(verticalAlignment = Alignment.CenterVertically) {
                        shownApp?.let {
                            appIcon(it, 36.dp)
                            Spacer(Modifier.width(10.dp))
                        }
                        Column {
                            Text(shownApp?.label ?: stringResource(R.string.app_name), style = MaterialTheme.typography.titleMedium)
                            shownApp?.let { Text(it.packageName, style = MaterialTheme.typography.labelSmall, color = MaterialTheme.colorScheme.onSurfaceVariant) }
                        }
                    }
                },
                navigationIcon = {
                    IconButton(onClick = { showGameSettings = false }) { Icon(Icons.AutoMirrored.Filled.ArrowBack, contentDescription = stringResource(R.string.action_back)) }
                },
                actions = {
                    if (activeApp != null && !settingsLocked && !virtualMode) {
                        Switch(
                            checked = enabled,
                            onCheckedChange = {
                                enabled = it
                                writeAppConfig(context, activeApp.packageName, enabled, emptyMap())
                            },
                        )
                    }
                    Box {
                        IconButton(onClick = { menuOpen = true }) { Icon(Icons.Default.MoreVert, contentDescription = stringResource(R.string.action_menu)) }
                        DropdownMenu(expanded = menuOpen, onDismissRequest = { menuOpen = false }) {
                            DropdownMenuItem(text = { Text(stringResource(R.string.menu_source_code)) }, leadingIcon = { Icon(Icons.Default.Code, null) }, onClick = {
                                menuOpen = false
                                openUrl(context, R.string.url_source_code)
                            })
                            DropdownMenuItem(text = { Text(stringResource(R.string.menu_donate)) }, leadingIcon = { Icon(Icons.Default.Favorite, null) }, onClick = {
                                menuOpen = false
                                openUrl(context, R.string.url_donate)
                            })
                            DropdownMenuItem(text = { Text(stringResource(R.string.menu_virtual_apps)) }, leadingIcon = { Icon(Icons.Default.PlayArrow, null) }, onClick = {
                                menuOpen = false
                                onVirtualApps()
                            })
                            DropdownMenuItem(text = { Text(stringResource(R.string.menu_settings)) }, leadingIcon = { Icon(Icons.Default.Settings, null) }, onClick = {
                                menuOpen = false
                                onSettings()
                            })
                        }
                    }
                },
            )
        }) { padding ->
            Column(Modifier.fillMaxSize().padding(padding).padding(16.dp).verticalScroll(rememberScrollState())) {
                lockedSettings(locked = settingsLocked) {
                    run {
                        Text(stringResource(R.string.section_device), style = MaterialTheme.typography.titleLarge, color = MaterialTheme.colorScheme.primary, modifier = Modifier.padding(bottom = 12.dp))
                        configDropdownRow(
                            label = stringResource(R.string.device_module),
                            value = selectedDeviceModule(settingValues, gpuConfigOptions.deviceModules),
                            options = listOf("Default", "Custom") + gpuConfigOptions.deviceModules.map { it.name },
                            dividerAfterFirst = true,
                            onCustomOptionClick = {
                                val currentProps = activeApp?.let { readDeviceModuleProps(context, it.packageName) }.orEmpty()
                                customDeviceValues = customDevicePropKeys.associateWith { currentProps[it].orEmpty() }
                                showCustomDeviceDialog = true
                            },
                            onSelect = { moduleName ->
                                if (moduleName == "Default") {
                                    saveDeviceModule(emptyMap())
                                } else {
                                    gpuConfigOptions.deviceModules.firstOrNull { it.name == moduleName }?.let { saveDeviceModule(it.props) }
                                }
                            },
                        )
                    }
                    run {
                        Text(stringResource(R.string.section_cpu), style = MaterialTheme.typography.titleLarge, color = MaterialTheme.colorScheme.primary, modifier = Modifier.padding(top = 12.dp, bottom = 12.dp))
                        val storedSocModel = settingValues["prop>ro.soc.model"].orEmpty()
                        val selectedCpuModel = when {
                            storedSocModel.isBlank() -> "Default"
                            gpuConfigOptions.cpuModels.any { it.socModel == storedSocModel } -> gpuConfigOptions.cpuModels.first { it.socModel == storedSocModel }.name
                            else -> "Custom"
                        }
                        configDropdownRow(
                            label = stringResource(R.string.cpu_model),
                            value = selectedCpuModel,
                            options = listOf("Default", "Custom") + gpuConfigOptions.cpuModels.map { it.name },
                            dividerAfterFirst = true,
                            onCustomOptionClick = {
                                val knownModel = gpuConfigOptions.cpuModels.firstOrNull { it.socModel == storedSocModel }
                                customCpuModel = storedSocModel.takeUnless { it.isBlank() || knownModel != null }.orEmpty()
                                customCpuManufacturer = settingValues["prop>ro.soc.manufacturer"].orEmpty().ifBlank { knownModel?.socManufacturer.orEmpty() }
                                customCpuInfo = activeApp?.let { readCpuInfo(context, it.packageName) }.orEmpty()
                                showCustomCpuDialog = true
                            },
                            onSelect = { modelName ->
                                if (modelName == "Default") {
                                    saveCpuModel(null, null, "")
                                } else {
                                    gpuConfigOptions.cpuModels.firstOrNull { it.name == modelName }?.let { model ->
                                        saveCpuModel(model.socModel, model.socManufacturer, model.cpuInfo)
                                    }
                                }
                            },
                        )
                        if (!virtualMode) {
                            configDropdownRow(
                                label = stringResource(R.string.cpu_governor),
                                value = settingValues["CPU_GOVERNOR"].orEmpty().ifBlank { "Default" },
                                options = listOf("Default") + cpuTuningOptions.governors,
                                dividerAfterFirst = true,
                                onSelect = { saveSetting("CPU_GOVERNOR", it) },
                            )
                            configDropdownRow(
                                label = stringResource(R.string.cpu_min_frequency),
                                value = settingValues["CPU_MIN_FREQUENCY"].orEmpty().ifBlank { "Default" },
                                options = listOf("Default") + cpuTuningOptions.frequencies,
                                dividerAfterFirst = true,
                                onSelect = { saveSetting("CPU_MIN_FREQUENCY", it) },
                            )
                            configDropdownRow(
                                label = stringResource(R.string.cpu_max_frequency),
                                value = settingValues["CPU_MAX_FREQUENCY"].orEmpty().ifBlank { "Default" },
                                options = listOf("Default") + cpuTuningOptions.frequencies,
                                dividerAfterFirst = true,
                                onSelect = { saveSetting("CPU_MAX_FREQUENCY", it) },
                            )
                        }
                    }
                    Text(stringResource(R.string.section_gpu), style = MaterialTheme.typography.titleLarge, color = MaterialTheme.colorScheme.primary, modifier = Modifier.padding(bottom = 12.dp))
                    configDropdownRow(
                        label = stringResource(R.string.gpu_name),
                        value = gpuName,
                        options = listOf("Default", "Custom") + gpuConfigOptions.gpuNames,
                        onCustomOptionClick = {
                            previousGpuName = gpuName
                            customGpuName = if (isCustomGpuValue(gpuName, gpuConfigOptions.gpuNames)) gpuName else ""
                            showCustomDialog = true
                        },
                        dividerAfterFirst = true,
                        onSelect = { selectedGpu ->
                            gpuName = selectedGpu
                            saveSetting("GPU_NAME", selectedGpu)
                        },
                    )
                    configDropdownRow(
                        label = stringResource(R.string.gpu_vendor),
                        value = settingValues["GPU_VENDOR"].orEmpty(),
                        options = gpuConfigOptions.gpuVendors,
                        dividerAfterFirst = true,
                        selectedDisplay = settingValues["GPU_VENDOR_CUSTOM"].orEmpty(),
                        onCustomOptionClick = {
                            val currentVendor = settingValues["GPU_VENDOR"].orEmpty()
                            customVendorDraft = if (currentVendor == "Custom") {
                                settingValues["GPU_VENDOR_CUSTOM"].orEmpty()
                            } else if (currentVendor !in gpuConfigOptions.gpuVendors) {
                                currentVendor
                            } else {
                                ""
                            }
                            showCustomVendorDialog = true
                        },
                        onSelect = { saveSetting("GPU_VENDOR", it) },
                    )
                    Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
                        Text(stringResource(R.string.gpu_advanced), style = MaterialTheme.typography.titleMedium, modifier = Modifier.weight(1f))
                        Switch(checked = advancedGpuSettings, onCheckedChange = { advancedGpuSettings = it })
                    }
                    AnimatedVisibility(
                        visible = advancedGpuSettings,
                        enter = expandVertically() + fadeIn(),
                        exit = shrinkVertically() + fadeOut(),
                    ) {
                        Column {
                            configDropdownRow(stringResource(R.string.gpu_type), settingValues["GPU_TYPE"].orEmpty(), gpuConfigOptions.gpuTypes, dividerAfterFirst = true) { saveSetting("GPU_TYPE", it) }
                            configTextRow(stringResource(R.string.gpu_vendor_id), settingValues["VENDOR_ID"].orEmpty(), "") { saveSetting("VENDOR_ID", it) }
                            configTextRow(stringResource(R.string.gpu_device_id), settingValues["DEVICE_ID"].orEmpty(), "") { saveSetting("DEVICE_ID", it) }
                            configDropdownRow(stringResource(R.string.gpu_opengl_es_version), settingValues["OPENGL_ES_VERSION"].orEmpty(), gpuConfigOptions.openGlEsVersions, dividerAfterFirst = true) { saveSetting("OPENGL_ES_VERSION", it) }
                            configDropdownRow(stringResource(R.string.gpu_vulkan_version), settingValues["VULKAN_VERSION"].orEmpty(), gpuConfigOptions.vulkanVersions, dividerAfterFirst = true) { saveSetting("VULKAN_VERSION", it) }
                            configDropdownRow(stringResource(R.string.gpu_glsl_version), settingValues["GLSL_VERSION"].orEmpty(), gpuConfigOptions.glslVersions, dividerAfterFirst = true) { saveSetting("GLSL_VERSION", it) }
                            configDropdownRow(stringResource(R.string.gpu_egl_version), settingValues["EGL_VERSION"].orEmpty(), gpuConfigOptions.eglVersions, dividerAfterFirst = true) { saveSetting("EGL_VERSION", it) }
                            configTextRow(stringResource(R.string.gpu_driver_version), settingValues["DRIVER_VERSION"].orEmpty(), "") { saveSetting("DRIVER_VERSION", it) }
                            configTextRow(stringResource(R.string.gpu_driver_name), settingValues["DRIVER_NAME"].orEmpty(), "") { saveSetting("DRIVER_NAME", it) }
                            configTextRow(stringResource(R.string.gpu_driver_info), settingValues["DRIVER_INFO"].orEmpty(), "") { saveSetting("DRIVER_INFO", it) }
                        }
                    }

                    Spacer(Modifier.size(20.dp))
                    Text(stringResource(R.string.section_graphics), style = MaterialTheme.typography.titleLarge, color = MaterialTheme.colorScheme.primary, modifier = Modifier.padding(bottom = 12.dp))
                    gameFpsSlider(
                        storedValue = settingValues["GAME_FPS"].orEmpty(),
                        enabled = activeApp != null,
                        unlockValue = settingValues["VIRTUAL_UNLOCK_FPS"].orEmpty(),
                        onUnlockValueChange = { saveSetting("VIRTUAL_UNLOCK_FPS", it) },
                    ) { saveSetting("GAME_FPS", it) }
                    textureQualitySettings(
                        values = settingValues,
                        enabled = activeApp != null,
                        onSettingChange = { key, value -> saveSetting(key, value) },
                    )

                    Spacer(Modifier.size(20.dp))
                    Text(stringResource(R.string.section_screen), style = MaterialTheme.typography.titleLarge, color = MaterialTheme.colorScheme.primary, modifier = Modifier.padding(bottom = 12.dp))
                    resolutionSlider(
                        storedValue = settingValues["SCREEN_RESOLUTION"].orEmpty(),
                        nativeWidth = screenOptions.nativeWidth,
                        nativeHeight = screenOptions.nativeHeight,
                        onCustomClick = {
                            screenCustomField = "SCREEN_RESOLUTION"
                            screenCustomDraft = (settingValues["SCREEN_RESOLUTION"].orEmpty().takeUnless { it == "Default" || it == "Custom" } ?: settingValues["SCREEN_RESOLUTION_CUSTOM"].orEmpty())
                        },
                    ) { saveSetting("SCREEN_RESOLUTION", it) }
                    upscalerSettings(
                        storedValue = settingValues[Upscaler.KEY].orEmpty(),
                        resolutionReduced = resolutionReduced(settingValues["SCREEN_RESOLUTION"].orEmpty(), screenOptions.nativeWidth, screenOptions.nativeHeight),
                        enabled = activeApp != null,
                    ) { saveSetting(Upscaler.KEY, it) }
                    screenFpsSlider(
                        storedValue = settingValues["SCREEN_FPS"].orEmpty(),
                    ) { saveSetting("SCREEN_FPS", it) }
                    frameBlendingSettings(
                        values = settingValues,
                        enabled = activeApp != null,
                        onSettingChange = { key, value -> saveSetting(key, value) },
                    )
                    fpsCounterSettings(settingValues["VIRTUAL_FPS_OVERLAY"].orEmpty(), enabled = activeApp != null) {
                        saveSetting("VIRTUAL_FPS_OVERLAY", it)
                    }
                    msCounterSettings(
                        settingValues["VIRTUAL_MS_COUNTER"].orEmpty(),
                        enabled = activeApp != null && settingValues["VIRTUAL_FPS_OVERLAY"] == "true",
                    ) { saveSetting("VIRTUAL_MS_COUNTER", it) }
                    configDropdownRow(
                        stringResource(R.string.screen_dpi),
                        settingValues["SCREEN_DPI"].orEmpty(),
                        listOf("Default", "Custom", "120", "160", "213", "240", "320", "400", "420", "440", "480", "560", "640"),
                        dividerAfterFirst = true,
                        onCustomOptionClick = {
                            screenCustomField = "SCREEN_DPI"
                            screenCustomDraft = (settingValues["SCREEN_DPI"].orEmpty().takeUnless { it == "Default" || it == "Custom" } ?: settingValues["SCREEN_DPI_CUSTOM"].orEmpty())
                        },
                        onSelect = { saveSetting("SCREEN_DPI", it) },
                    )
                    val storedScreenModes = settingValues["SCREEN_MODES"].orEmpty()
                    val availableScreenModes = (if (storedScreenModes.isBlank()) screenOptions.modes else storedScreenModes.split(',', '\n')).filter { it.isNotBlank() }
                    val firstScreenMode = availableScreenModes.firstOrNull()?.let { parseScreenMode(it).toConfigString() }.orEmpty()
                    val openScreenModes = {
                        screenModesDraft = availableScreenModes.map(::parseScreenMode)
                        showScreenModesDialog = true
                    }
                    Row(
                        Modifier.fillMaxWidth().clickable { openScreenModes() }.padding(vertical = 8.dp),
                        verticalAlignment = Alignment.CenterVertically,
                    ) {
                        Column(Modifier.weight(1f)) {
                            Text(stringResource(R.string.screen_modes), style = MaterialTheme.typography.titleMedium)
                            if (firstScreenMode.isNotBlank()) {
                                Text(firstScreenMode, style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.onSurfaceVariant)
                            }
                        }
                        IconButton(onClick = openScreenModes) {
                            Icon(Icons.Default.Edit, contentDescription = stringResource(R.string.screen_modes_edit))
                        }
                    }

                    Spacer(Modifier.size(20.dp))
                    Text(stringResource(R.string.section_touch), style = MaterialTheme.typography.titleLarge, color = MaterialTheme.colorScheme.primary, modifier = Modifier.padding(bottom = 12.dp))
                    touchSensitivitySettings(
                        values = settingValues,
                        enabled = activeApp != null,
                        onSettingChange = { key, value -> saveSetting(key, value) },
                    )

                    frameGenerationSettings(
                        values = settingValues,
                        enabled = activeApp != null,
                        onSettingChange = { key, value -> saveSetting(key, value) },
                    )

                    motionBlurSettings(
                        values = settingValues,
                        enabled = activeApp != null,
                        showRestartHint = true,
                        onSettingChange = { key, value -> saveSetting(key, value) },
                    )

                    if (virtualMode) {
                        Button(
                            enabled = activeApp != null && !virtualAppStarting,
                            onClick = { activeApp?.packageName?.let { launchGame(it) } },
                            modifier = Modifier.fillMaxWidth(),
                        ) {
                            Text(stringResource(if (virtualAppStarting) R.string.virtual_app_starting else R.string.virtual_app_launch))
                        }
                        TextButton(onClick = {
                            scope.launch {
                                sessionLog = withContext(Dispatchers.IO) { VirtualSessionLog.read(context) }
                            }
                        }) { Text(stringResource(R.string.virtual_session_log)) }
                        virtualAppError?.let { error ->
                            Text(stringResource(R.string.virtual_app_error, error), color = MaterialTheme.colorScheme.error)
                        }
                    }
                }
            }
        }
    }

    if (showCustomCpuDialog && activeApp != null) {
        AlertDialog(
            onDismissRequest = { showCustomCpuDialog = false },
            title = { Text(stringResource(R.string.custom_cpu_model)) },
            text = {
                Column(Modifier.heightIn(max = 480.dp).verticalScroll(rememberScrollState())) {
                    OutlinedTextField(
                        value = customCpuModel,
                        onValueChange = { customCpuModel = it },
                        label = { Text("ro.soc.model") },
                        singleLine = true,
                        modifier = Modifier.fillMaxWidth(),
                    )
                    OutlinedTextField(
                        value = customCpuManufacturer,
                        onValueChange = { customCpuManufacturer = it },
                        label = { Text("ro.soc.manufacturer") },
                        placeholder = { Text(stringResource(R.string.gpu_vendor_example)) },
                        singleLine = true,
                        modifier = Modifier.fillMaxWidth().padding(top = 8.dp),
                    )
                    OutlinedTextField(
                        value = customCpuInfo,
                        onValueChange = { customCpuInfo = it },
                        label = { Text("cpuinfo") },
                        minLines = 8,
                        modifier = Modifier.fillMaxWidth().padding(top = 8.dp),
                    )
                }
            },
            confirmButton = {
                TextButton(onClick = {
                    saveCpuModel(customCpuModel.trim(), customCpuManufacturer.trim(), customCpuInfo.trimEnd())
                    showCustomCpuDialog = false
                }) { Text(stringResource(R.string.action_save)) }
            },
            dismissButton = { TextButton(onClick = { showCustomCpuDialog = false }) { Text(stringResource(R.string.action_close)) } },
        )
    }

    if (showCustomDialog && activeApp != null) {
        AlertDialog(
            onDismissRequest = {
                gpuName = previousGpuName
                showCustomDialog = false
            },
            title = { Text(stringResource(R.string.custom_gpu_name)) },
            text = {
                OutlinedTextField(
                    value = customGpuName,
                    onValueChange = { customGpuName = it },
                    label = { Text(stringResource(R.string.gpu_name)) },
                    singleLine = true,
                )
            },
            confirmButton = {
                TextButton(onClick = {
                    gpuName = customGpuName
                    prefs.edit().remove("gpu_custom_name_${activeApp.packageName}").apply()
                    saveSetting("GPU_NAME", customGpuName)
                    showCustomDialog = false
                }) { Text(stringResource(R.string.action_save)) }
            },
            dismissButton = {
                TextButton(onClick = {
                    gpuName = previousGpuName
                    showCustomDialog = false
                }) { Text(stringResource(R.string.action_close)) }
            },
        )
    }

    if (showCustomVendorDialog && activeApp != null) {
        AlertDialog(
            onDismissRequest = { showCustomVendorDialog = false },
            title = { Text(stringResource(R.string.custom_gpu_vendor)) },
            text = {
                OutlinedTextField(
                    value = customVendorDraft,
                    onValueChange = { customVendorDraft = it },
                    label = { Text(stringResource(R.string.gpu_vendor)) },
                    singleLine = true,
                )
            },
            confirmButton = {
                TextButton(onClick = {
                    saveSetting("GPU_VENDOR", customVendorDraft)
                    showCustomVendorDialog = false
                }) { Text(stringResource(R.string.action_save)) }
            },
            dismissButton = { TextButton(onClick = { showCustomVendorDialog = false }) { Text(stringResource(R.string.action_close)) } },
        )
    }

    screenCustomField?.let { field ->
        AlertDialog(
            onDismissRequest = { screenCustomField = null },
            title = { Text(stringResource(R.string.custom_value, stringResource(screenFieldLabel(field)))) },
            text = {
                OutlinedTextField(
                    value = screenCustomDraft,
                    onValueChange = { screenCustomDraft = it },
                    label = { Text(stringResource(screenFieldLabel(field))) },
                    singleLine = true,
                )
            },
            confirmButton = {
                TextButton(onClick = {
                    saveSetting(field, screenCustomDraft)
                    screenCustomField = null
                }) { Text(stringResource(R.string.action_save)) }
            },
            dismissButton = { TextButton(onClick = { screenCustomField = null }) { Text(stringResource(R.string.action_close)) } },
        )
    }

    if (showScreenModesDialog) {
        AlertDialog(
            onDismissRequest = { showScreenModesDialog = false },
            title = { Text(stringResource(R.string.screen_modes)) },
            text = {
                Column(Modifier.heightIn(max = 480.dp).verticalScroll(rememberScrollState())) {
                    screenModesDraft.forEachIndexed { index, parts ->
                        Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
                            OutlinedTextField(
                                value = parts.height,
                                onValueChange = { updated -> screenModesDraft = screenModesDraft.toMutableList().also { it[index] = parts.copy(height = updated) } },
                                label = { Text(stringResource(R.string.screen_height), style = MaterialTheme.typography.labelSmall) },
                                keyboardOptions = KeyboardOptions(keyboardType = KeyboardType.Number),
                                singleLine = true,
                                modifier = Modifier.width(72.dp),
                            )
                            Spacer(Modifier.width(4.dp))
                            OutlinedTextField(
                                value = parts.width,
                                onValueChange = { updated -> screenModesDraft = screenModesDraft.toMutableList().also { it[index] = parts.copy(width = updated) } },
                                label = { Text(stringResource(R.string.screen_width), style = MaterialTheme.typography.labelSmall) },
                                keyboardOptions = KeyboardOptions(keyboardType = KeyboardType.Number),
                                singleLine = true,
                                modifier = Modifier.width(72.dp),
                            )
                            Spacer(Modifier.width(4.dp))
                            OutlinedTextField(
                                value = parts.hz,
                                onValueChange = { updated -> screenModesDraft = screenModesDraft.toMutableList().also { it[index] = parts.copy(hz = updated) } },
                                label = { Text("Hz", style = MaterialTheme.typography.labelSmall) },
                                keyboardOptions = KeyboardOptions(keyboardType = KeyboardType.Decimal),
                                singleLine = true,
                                modifier = Modifier.width(72.dp),
                            )
                            IconButton(onClick = { screenModeToDelete = index }) {
                                Icon(Icons.Default.Delete, contentDescription = stringResource(R.string.screen_mode_delete))
                            }
                        }
                        Spacer(Modifier.size(8.dp))
                    }
                    TextButton(onClick = { screenModesDraft = screenModesDraft + ScreenModeParts("", "", "") }) { Text("+") }
                }
            },
            confirmButton = {
                Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceBetween) {
                    TextButton(onClick = { screenModesDraft = screenOptions.modes.map(::parseScreenMode) }) { Text(stringResource(R.string.action_reset)) }
                    TextButton(onClick = { showScreenModesDialog = false }) { Text(stringResource(R.string.action_close)) }
                    TextButton(onClick = {
                        saveSetting("SCREEN_MODES", screenModesDraft.joinToString(",") { it.toConfigString() })
                        showScreenModesDialog = false
                    }) { Text(stringResource(R.string.action_save)) }
                }
            },
        )
    }

    screenModeToDelete?.let { index ->
        AlertDialog(
            onDismissRequest = { screenModeToDelete = null },
            title = { Text(stringResource(R.string.screen_mode_delete_title)) },
            text = { Text(stringResource(R.string.screen_mode_delete_message)) },
            confirmButton = {
                TextButton(onClick = {
                    screenModesDraft = screenModesDraft.filterIndexed { row, _ -> row != index }
                    screenModeToDelete = null
                }) { Text(stringResource(R.string.action_delete)) }
            },
            dismissButton = { TextButton(onClick = { screenModeToDelete = null }) { Text(stringResource(R.string.action_cancel)) } },
        )
    }

    if (showCustomDeviceDialog && activeApp != null) {
        AlertDialog(
            onDismissRequest = { showCustomDeviceDialog = false },
            title = { Text(stringResource(R.string.set_props)) },
            text = {
                Column(Modifier.heightIn(max = 480.dp).verticalScroll(rememberScrollState())) {
                    customDevicePropKeys.forEach { propName ->
                        Column(Modifier.fillMaxWidth().padding(vertical = 4.dp)) {
                            Text(propName, style = MaterialTheme.typography.labelMedium)
                            OutlinedTextField(
                                value = customDeviceValues[propName].orEmpty(),
                                onValueChange = { value -> customDeviceValues = customDeviceValues + (propName to value) },
                                label = { Text(stringResource(R.string.prop_value)) },
                                singleLine = true,
                                modifier = Modifier.fillMaxWidth(),
                            )
                        }
                    }
                }
            },
            confirmButton = {
                TextButton(onClick = {
                    saveDeviceModule(customDeviceValues.filterValues { it.isNotBlank() })
                    showCustomDeviceDialog = false
                }) { Text(stringResource(R.string.action_save)) }
            },
            dismissButton = { TextButton(onClick = { showCustomDeviceDialog = false }) { Text(stringResource(R.string.action_close)) } },
        )
    }

    if (showPicker) {
        appPicker(
            apps = apps,
            selected = selected,
            pending = pending,
            onPendingChange = { pending = it },
            search = appSearch,
            onSearchChange = { appSearch = it },
            showSystemApps = showSystemApps,
            onShowSystemAppsChange = { showSystemApps = it },
            onSave = {
                selected = pending
                if (activePackage !in pending) activePackage = pending.sorted().firstOrNull()
                prefs.edit().putStringSet("selected_apps", selected).putString("active_package", activePackage).apply()
                showPicker = false
            },
            onDismiss = { showPicker = false },
        )
    }
}

@Composable
private fun configDropdownRow(
    label: String,
    value: String,
    options: List<String>,
    dividerAfterFirst: Boolean = false,
    selectedDisplay: String = "",
    onCustomOptionClick: (() -> Unit)? = null,
    onSelect: (String) -> Unit,
) {
    var expanded by remember(label) { mutableStateOf(false) }
    Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
        Column(Modifier.weight(1f).clickable { expanded = true }.padding(vertical = 8.dp)) {
            Text(label, style = MaterialTheme.typography.titleMedium)
            val displayValue = if (value == "Custom" && selectedDisplay.isNotBlank()) "Custom: $selectedDisplay" else value.ifBlank { "Default" }
            Text(displayValue, style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.onSurfaceVariant)
        }
        Box(Modifier.wrapContentSize(Alignment.TopEnd)) {
            IconButton(onClick = { expanded = true }) {
                Icon(Icons.Default.ArrowDropDown, contentDescription = "Select $label")
            }
            DropdownMenu(expanded = expanded, onDismissRequest = { expanded = false }) {
                Column(Modifier.heightIn(max = 360.dp).verticalScroll(rememberScrollState())) {
                    options.forEachIndexed { index, option ->
                        val selected = value == option ||
                            (value.isBlank() && option == "Default") ||
                            (option == "Custom" && value.isNotBlank() && value !in options)
                        DropdownMenuItem(
                            modifier = if (selected) Modifier.background(MaterialTheme.colorScheme.secondaryContainer) else Modifier,
                            text = { Text(option, color = if (selected) MaterialTheme.colorScheme.onSecondaryContainer else MaterialTheme.colorScheme.onSurface) },
                            trailingIcon = if (option == "Custom" && onCustomOptionClick != null) {
                                { Icon(Icons.Default.Edit, contentDescription = "Edit custom $label") }
                            } else {
                                null
                            },
                            onClick = {
                                if (option == "Custom" && onCustomOptionClick != null) onCustomOptionClick() else onSelect(option)
                                expanded = false
                            },
                        )
                        if ((options.contains("Custom") && option == "Custom") || (!options.contains("Custom") && dividerAfterFirst && index == 0)) {
                            HorizontalDivider()
                        }
                    }
                }
            }
        }
    }
}

@Composable
private fun configBooleanOverrideRow(label: String, value: String, onSelect: (String) -> Unit) {
    val selectedValue = when (value.lowercase()) {
        "true", "1" -> "On"
        "false", "0" -> "Off"
        else -> "Default"
    }
    configDropdownRow(
        label = label,
        value = selectedValue,
        options = listOf("Default", "On", "Off"),
        dividerAfterFirst = true,
        onSelect = onSelect,
    )
}

@Composable
private fun configTextRow(
    label: String,
    value: String,
    defaultValue: String,
    isUint32: Boolean = false,
    onValueChange: (String) -> Unit,
) {
    Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
        OutlinedTextField(
            value = value,
            onValueChange = { newValue ->
                if (!isUint32 || newValue.isEmpty() || (newValue.all(Char::isDigit) && newValue.toULongOrNull()?.let { it <= 4_294_967_295uL } == true)) {
                    onValueChange(newValue)
                }
            },
            label = { Text(label) },
            keyboardOptions = KeyboardOptions(keyboardType = if (isUint32) KeyboardType.Number else KeyboardType.Text),
            singleLine = true,
            modifier = Modifier.weight(1f),
        )
        IconButton(onClick = { onValueChange(defaultValue) }) {
            Icon(Icons.Default.Refresh, contentDescription = "Reset $label")
        }
    }
}

private fun isCustomGpuValue(value: String, gpuNames: List<String>): Boolean = value == "Custom" || (value.isNotBlank() && value != "Default" && value !in gpuNames)

private fun selectedDeviceModule(values: Map<String, String>, modules: List<DeviceModule>): String {
    val props = values.filterKeys { it.startsWith("prop>") && it != "prop>ro.soc.model" && it != "prop>ro.soc.manufacturer" }.mapKeys { it.key.removePrefix("prop>") }
    if (props.isEmpty()) return "Default"
    return modules.firstOrNull { it.props == props }?.name ?: "Custom"
}

private fun readDeviceModuleProps(context: Context, packageName: String): Map<String, String> = readAppConfig(context, packageName).stringPropertyNames().asSequence()
    .filter { it.startsWith("prop>") && it != "prop>ro.soc.model" && it != "prop>ro.soc.manufacturer" }
    .associate { key -> key.removePrefix("prop>") to readAppConfig(context, packageName).getProperty(key) }

private val customDevicePropKeys = listOf(
    "ro.product.system_ext.device",
    "ro.product.brand",
    "ro.product.vendor.manufacturer",
    "ro.product.product.name",
    "ro.product.system.manufacturer",
    "ro.product.product.device",
    "ro.product.vendor.device",
    "ro.product.system.brand",
    "ro.product.vendor.name",
    "ro.product.system.model",
    "ro.product.system_ext.model",
    "ro.product.model",
    "ro.product.system.device",
    "ro.product.odm.brand",
    "ro.product.odm.manufacturer",
    "ro.product.system_ext.brand",
    "ro.product.system_ext.name",
    "ro.product.name",
    "ro.product.odm.model",
    "ro.product.system_ext.manufacturer",
    "ro.product.manufacturer",
    "ro.product.vendor.model",
    "ro.product.odm.device",
    "ro.product.vendor.brand",
    "ro.product.system.name",
    "ro.product.product.model",
    "ro.product.odm.name",
    "ro.product.product.brand",
    "ro.product.product.manufacturer",
    "ro.product.device",
)

private fun writeDeviceModuleConfig(
    context: Context,
    packageName: String,
    enabled: Boolean,
    deviceProps: Map<String, String>,
) {
    val file = appConfigFile(context, packageName)
    file.parentFile?.mkdirs()
    val properties = readAppConfig(context, packageName)
    properties.stringPropertyNames().filter { it.startsWith("prop>") && it != "prop>ro.soc.model" && it != "prop>ro.soc.manufacturer" }.forEach(properties::remove)
    properties.remove("DEVICE_MODULE")
    deviceProps.forEach { (key, value) -> properties.setProperty("prop>$key", value) }
    properties.setProperty("ENABLED", enabled.toString())
    file.outputStream().use { properties.store(it, null) }
}

private fun appConfigFile(context: Context, packageName: String): File = File(File(context.filesDir, "config"), packageName)

private fun writeCpuModelConfig(context: Context, packageName: String, enabled: Boolean, socModel: String?, socManufacturer: String?, cpuInfo: String) {
    val file = appConfigFile(context, packageName)
    file.parentFile?.mkdirs()
    val properties = readAppConfig(context, packageName)
    if (socModel.isNullOrBlank()) {
        properties.remove("prop>ro.soc.model")
        properties.remove("prop>ro.soc.manufacturer")
    } else {
        properties.setProperty("prop>ro.soc.model", socModel)
        if (socManufacturer.isNullOrBlank()) properties.remove("prop>ro.soc.manufacturer") else properties.setProperty("prop>ro.soc.manufacturer", socManufacturer)
    }
    properties.setProperty("ENABLED", enabled.toString())
    file.outputStream().use { properties.store(it, null) }

    // Per package in both modes: the virtual environment and the Magisk module
    // companion both read cpuinfo_<package> when the profile sets a SoC model.
    val cpuInfoFile = File(File(context.filesDir, "config"), "cpuinfo_$packageName")
    cpuInfoFile.parentFile?.mkdirs()
    if (socModel.isNullOrBlank() || cpuInfo.isBlank()) cpuInfoFile.delete() else cpuInfoFile.writeText(normalizedCpuInfo(cpuInfo))
}

// The virtual environment and the module's companion read cpuinfo_<package>
// whenever the profile sets prop>ro.soc.model. Recreate it when it is missing:
// from the bundled model with that SoC, or from the shared file older versions
// wrote in non-virtual mode.
private fun ensureCpuInfoFile(context: Context, packageName: String, models: List<CpuModel>) {
    runCatching {
        val config = File(context.filesDir, "config")
        val target = File(config, "cpuinfo_$packageName")
        if (target.isFile && target.length() > 0) return
        val socModel = readAppConfig(context, packageName).getProperty("prop>ro.soc.model").orEmpty().trim()
        if (socModel.isEmpty()) return
        val text = models.firstOrNull { it.socModel == socModel }?.cpuInfo?.takeIf(String::isNotBlank)
            ?: File(config, "cpuinfo").takeIf(File::isFile)?.readText()?.takeIf(String::isNotBlank)
            ?: return
        config.mkdirs()
        target.writeText(normalizedCpuInfo(text))
    }
}

// The module serves this text as /proc/cpuinfo as is, so store the kernel layout
// the virtual environment would produce; keep the text when it cannot be parsed.
private fun normalizedCpuInfo(text: String): String = runCatching { VirtualCpuInfo.normalize(text) }.getOrDefault(text)

private fun readCpuInfo(context: Context, packageName: String? = null): String = runCatching {
    val config = File(context.filesDir, "config")
    (packageName?.let { File(config, "cpuinfo_$it") }?.takeIf(File::isFile) ?: File(config, "cpuinfo").takeIf(File::isFile))?.readText().orEmpty()
}.getOrDefault("")

private fun readAppConfig(context: Context, packageName: String): Properties = Properties().apply {
    appConfigFile(context, packageName).takeIf(File::exists)?.inputStream()?.use(::load)
}

private fun writeAppConfig(context: Context, packageName: String, enabled: Boolean, updates: Map<String, String>) {
    val file = appConfigFile(context, packageName)
    file.parentFile?.mkdirs()
    val properties = readAppConfig(context, packageName)
    val oldCustomVendor = properties.getProperty("GPU_VENDOR_CUSTOM")
    if (properties.getProperty("GPU_VENDOR") == "Custom" && !oldCustomVendor.isNullOrBlank()) {
        properties.setProperty("GPU_VENDOR", oldCustomVendor)
    }
    properties.remove("GPU_VENDOR_CUSTOM")
    listOf("SCREEN_RESOLUTION", "SCREEN_FPS", "SCREEN_DPI").forEach { key ->
        val oldCustomValue = properties.getProperty("${key}_CUSTOM")
        if (properties.getProperty(key) == "Custom" && !oldCustomValue.isNullOrBlank()) {
            properties.setProperty(key, oldCustomValue)
        }
        properties.remove("${key}_CUSTOM")
    }
    updates.forEach { (key, value) -> properties.setProperty(key, value) }
    properties.setProperty("ENABLED", enabled.toString())
    file.outputStream().use { properties.store(it, null) }
}

private data class ScreenModeParts(val height: String, val width: String, val hz: String)

private fun parseScreenMode(value: String): ScreenModeParts {
    val match = Regex("""\s*(\d+)\s*x\s*(\d+)\s+([\d.]+)\s*(?:Hz)?\s*""", RegexOption.IGNORE_CASE).matchEntire(value)
    return if (match == null) {
        ScreenModeParts("", "", "")
    } else {
        ScreenModeParts(match.groupValues[2], match.groupValues[1], match.groupValues[3])
    }
}

private fun ScreenModeParts.toConfigString(): String = if (height.isBlank() && width.isBlank() && hz.isBlank()) "" else "${width}x$height $hz"

private fun screenFieldLabel(key: String): Int = when (key) {
    "SCREEN_RESOLUTION" -> R.string.resolution_title
    "SCREEN_FPS" -> R.string.screen_fps_short
    else -> R.string.screen_dpi
}

private data class CpuTuningOptions(val governors: List<String>, val frequencies: List<String>)

private fun loadCpuTuningOptions(): CpuTuningOptions {
    val cpu0Cpufreq = File("/sys/devices/system/cpu/cpu0/cpufreq")
    fun readTokens(fileName: String): List<String> = runCatching {
        File(cpu0Cpufreq, fileName).readText().trim().split(Regex("\\s+"))
    }.getOrDefault(emptyList()).filter { it.isNotBlank() && it != "\u0000" }.distinct()

    val governors = readTokens("scaling_available_governors").ifEmpty {
        readTokens("scaling_governor")
    }.sorted()
    val rawFrequencies = readTokens("scaling_available_frequencies").mapNotNull(String::toLongOrNull).distinct().sorted()
        .ifEmpty {
            listOf("cpuinfo_min_freq", "cpuinfo_max_freq").flatMap(::readTokens).mapNotNull(String::toLongOrNull).distinct().sorted()
        }
    val frequencies = rawFrequencies.map(::formatCpuFrequency).distinct()
    return CpuTuningOptions(governors, frequencies)
}

private fun formatCpuFrequency(kilohertz: Long): String {
    val ghz = String.format(Locale.US, "%.2f", kilohertz / 1_000_000.0).trimEnd('0').trimEnd('.')
    return "$ghz GHz"
}

private data class ScreenOptions(
    val modes: List<String>,
    /** Largest display mode in the current orientation; 0 when unknown. */
    val nativeWidth: Int = 0,
    val nativeHeight: Int = 0,
)

@Suppress("DEPRECATION")
private fun loadScreenOptions(context: Context): ScreenOptions = runCatching {
    val display = if (android.os.Build.VERSION.SDK_INT >= 30) {
        context.display
    } else {
        (context.getSystemService(Context.WINDOW_SERVICE) as WindowManager).defaultDisplay
    } ?: return@runCatching ScreenOptions(emptyList())
    val realSize = Point()
    display.getRealSize(realSize)
    val portrait = realSize.y >= realSize.x
    fun dimensions(mode: Display.Mode): Pair<Int, Int> {
        val shortSide = minOf(mode.physicalWidth, mode.physicalHeight)
        val longSide = maxOf(mode.physicalWidth, mode.physicalHeight)
        return if (portrait) shortSide to longSide else longSide to shortSide
    }
    val modes = display.supportedModes.map { mode ->
        val (width, height) = dimensions(mode)
        "${width}x$height ${String.format(Locale.US, "%.1f", mode.refreshRate)}"
    }.distinct()
    val largest = display.supportedModes.maxByOrNull { it.physicalWidth.toLong() * it.physicalHeight }
        ?: return@runCatching ScreenOptions(modes)
    val (originalWidth, originalHeight) = dimensions(largest)
    ScreenOptions(modes, originalWidth, originalHeight)
}.getOrDefault(ScreenOptions(emptyList()))

private data class GpuConfigOptions(
    val gpuNames: List<String> = emptyList(),
    val gpuVendors: List<String> = emptyList(),
    val gpuTypes: List<String> = emptyList(),
    val openGlEsVersions: List<String> = emptyList(),
    val vulkanVersions: List<String> = emptyList(),
    val glslVersions: List<String> = emptyList(),
    val eglVersions: List<String> = emptyList(),
    val deviceModules: List<DeviceModule> = emptyList(),
    val cpuModels: List<CpuModel> = emptyList(),
)

private data class DeviceModule(val name: String, val props: Map<String, String>)

private data class CpuModel(val name: String, val socModel: String, val socManufacturer: String, val cpuInfo: String)

private fun loadGpuConfigOptions(context: Context): GpuConfigOptions = runCatching {
    val config = context.assets.open("config.json").bufferedReader().use { JSONObject(it.readText()) }
    fun values(key: String): List<String> {
        val array = config.getJSONArray(key)
        return List(array.length()) { index -> array.getString(index) }
    }
    val cpuModelsJson = config.getJSONArray("cpuModels")
    val cpuModels = List(cpuModelsJson.length()) { index ->
        val item = cpuModelsJson.getJSONObject(index)
        CpuModel(item.getString("name"), item.getString("socModel"), item.optString("socManufacturer"), item.getString("cpuInfo"))
    }
    val modulesJson = config.getJSONArray("deviceModules")
    val modules = List(modulesJson.length()) { index ->
        val item = modulesJson.getJSONObject(index)
        val propsJson = item.getJSONObject("props")
        val props = propsJson.keys().asSequence().associateWith { key -> propsJson.getString(key) }
        DeviceModule(item.getString("name"), props)
    }
    GpuConfigOptions(
        gpuNames = values("gpuNames"),
        gpuVendors = values("gpuVendors"),
        gpuTypes = values("gpuTypes"),
        openGlEsVersions = values("openGlEsVersions"),
        vulkanVersions = values("vulkanVersions"),
        glslVersions = values("glslVersions"),
        eglVersions = values("eglVersions"),
        deviceModules = modules,
        cpuModels = cpuModels,
    )
}.getOrDefault(GpuConfigOptions())

private fun loadApps(context: Context): List<InstalledApp> {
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
private fun appPicker(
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
                            // Null Game Turbo itself is listed gray and cannot be picked.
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
private fun appIcon(app: InstalledApp, size: Dp = 40.dp) {
    val icon = remember(app.packageName) { app.icon.toBitmap(96, 96).asImageBitmap() }
    Image(bitmap = icon, contentDescription = app.label, modifier = Modifier.size(size))
}

private fun openUrl(context: Context, id: Int) {
    runCatching { context.startActivity(Intent(Intent.ACTION_VIEW, Uri.parse(context.getString(id)))) }
}
