// The home screen and the settings of the game chosen on it
package com.yassernull.robiangameturbo.ui.activities

import android.content.ClipData
import android.content.ClipboardManager
import android.content.Context
import android.content.Intent
import android.net.Uri
import android.os.Build
import androidx.activity.compose.BackHandler
import androidx.compose.animation.AnimatedVisibility
import androidx.compose.animation.expandVertically
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.animation.shrinkVertically
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Code
import androidx.compose.material.icons.filled.Favorite
import androidx.compose.material.icons.filled.Memory
import androidx.compose.material.icons.filled.PlayArrow
import androidx.compose.material.icons.filled.Refresh
import androidx.compose.material.icons.filled.Settings
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.Button
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Switch
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.produceState
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.unit.dp
import androidx.core.graphics.drawable.toBitmap
import com.yassernull.robiangameturbo.R
import com.yassernull.robiangameturbo.config.customDevicePropKeys
import com.yassernull.robiangameturbo.config.ensureCpuInfoFile
import com.yassernull.robiangameturbo.config.loadCpuTuningOptions
import com.yassernull.robiangameturbo.config.loadGpuConfigOptions
import com.yassernull.robiangameturbo.config.loadScreenOptions
import com.yassernull.robiangameturbo.config.readAppConfig
import com.yassernull.robiangameturbo.config.readCpuInfo
import com.yassernull.robiangameturbo.config.readDeviceModuleProps
import com.yassernull.robiangameturbo.config.selectedDeviceModule
import com.yassernull.robiangameturbo.config.writeAppConfig
import com.yassernull.robiangameturbo.config.writeCpuModelConfig
import com.yassernull.robiangameturbo.config.writeDeviceModuleConfig
import com.yassernull.robiangameturbo.graphics.Upscaler
import com.yassernull.robiangameturbo.overlay.showFloatingControlsFor
import com.yassernull.robiangameturbo.system.CpuTuning
import com.yassernull.robiangameturbo.ui.components.DiagnosticText
import com.yassernull.robiangameturbo.ui.components.configDropdownRow
import com.yassernull.robiangameturbo.ui.components.dpiSlider
import com.yassernull.robiangameturbo.ui.components.frameBlendingSettings
import com.yassernull.robiangameturbo.ui.components.frameGenerationSettings
import com.yassernull.robiangameturbo.ui.components.gameFpsSlider
import com.yassernull.robiangameturbo.ui.components.lowLatencySwitch
import com.yassernull.robiangameturbo.ui.components.motionBlurSettings
import com.yassernull.robiangameturbo.ui.components.overlayCounterSettings
import com.yassernull.robiangameturbo.ui.components.resolutionReduced
import com.yassernull.robiangameturbo.ui.components.resolutionSlider
import com.yassernull.robiangameturbo.ui.components.screenFpsSlider
import com.yassernull.robiangameturbo.ui.components.switchRow
import com.yassernull.robiangameturbo.ui.components.textureQualitySettings
import com.yassernull.robiangameturbo.ui.components.touchSensitivitySettings
import com.yassernull.robiangameturbo.ui.components.upscalerSettings
import com.yassernull.robiangameturbo.ui.home.HomeGame
import com.yassernull.robiangameturbo.ui.home.gameHome
import com.yassernull.robiangameturbo.virtual.VirtualAppLauncher
import com.yassernull.robiangameturbo.virtual.VirtualMode
import com.yassernull.robiangameturbo.virtual.VirtualSessionLog
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext

@Composable
internal fun mainScreen(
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
    var showGameSettings by rememberSaveable { mutableStateOf(false) }
    var settingsSection by rememberSaveable { mutableStateOf(GameSettingsSection.DEVICE) }
    val cpuTuningOptions = remember { loadCpuTuningOptions() }
    val rooted by produceState(false, showGameSettings) { if (showGameSettings) value = withContext(Dispatchers.IO) { CpuTuning.hasRoot() } }
    val screenOptions = remember { loadScreenOptions(context) }
    var screenCustomField by remember { mutableStateOf<String?>(null) }
    var screenCustomDraft by remember { mutableStateOf("") }

    sessionLog?.let { log ->
        AlertDialog(
            onDismissRequest = { sessionLog = null },
            title = { Text(stringResource(R.string.virtual_session_log)) },
            text = { DiagnosticText(log.ifBlank { stringResource(R.string.session_log_empty) }) },
            confirmButton = {
                TextButton(onClick = {
                    val clipboard = context.getSystemService(Context.CLIPBOARD_SERVICE) as ClipboardManager
                    clipboard.setPrimaryClip(ClipData.newPlainText(context.getString(R.string.virtual_session_log), log))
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
            // The library that signs games needs Android 8.
            onPatchGame = if (Build.VERSION.SDK_INT >= 26) ({ context.startActivity(Intent(context, PatchGameActivity::class.java)) }) else null,
        )
    } else {
        // Without a selected game the game settings are shown grayed and cannot be
        // changed; the app's own under More stay available.
        val settingsLocked = settingsWithoutGame || activeApp == null
        val shownApp = activeApp.takeUnless { settingsLocked }
        gameSettingsLayout(
            name = shownApp?.label ?: stringResource(R.string.app_name),
            packageName = shownApp?.packageName,
            icon = shownApp?.let { app -> { appIcon(app, 36.dp) } },
            section = settingsSection,
            onSection = { settingsSection = it },
            onBack = { showGameSettings = false },
        ) {
            // Without it none of the settings below apply, so it is above every section.
            if (shownApp != null && !virtualMode) {
                switchRow(stringResource(R.string.menu_apply_settings), enabled) {
                    enabled = it
                    writeAppConfig(context, shownApp.packageName, enabled, emptyMap())
                }
            }
            lockedSettings(locked = settingsLocked) {
                when (settingsSection) {
                    GameSettingsSection.DEVICE -> {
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

                    GameSettingsSection.CPU -> {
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
                        switchRow(
                            title = stringResource(R.string.menu_performance_mode),
                            checked = settingValues[CpuTuning.PERFORMANCE_KEY].toBoolean() && rooted,
                            enabled = rooted,
                            icon = Icons.Default.Memory,
                        ) { saveSetting(CpuTuning.PERFORMANCE_KEY, it.toString()) }
                        for ((label, key, choices) in listOf(
                            Triple(R.string.cpu_governor, CpuTuning.GOVERNOR_KEY, cpuTuningOptions.governors),
                            Triple(R.string.cpu_min_frequency, CpuTuning.MIN_KEY, cpuTuningOptions.frequencies),
                            Triple(R.string.cpu_max_frequency, CpuTuning.MAX_KEY, cpuTuningOptions.frequencies),
                        )) {
                            configDropdownRow(
                                label = stringResource(label),
                                value = settingValues[key].orEmpty().ifBlank { "Default" },
                                options = listOf("Default") + choices,
                                enabled = rooted,
                                dividerAfterFirst = true,
                                onSelect = { saveSetting(key, it) },
                            )
                        }
                    }

                    GameSettingsSection.GPU -> {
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
                    }

                    GameSettingsSection.FRAMES -> {
                        frameGenerationSettings(
                            values = settingValues,
                            enabled = activeApp != null,
                            onSettingChange = { key, value -> saveSetting(key, value) },
                        )
                        gameFpsSlider(
                            storedValue = settingValues["GAME_FPS"].orEmpty(),
                            enabled = activeApp != null,
                            unlockValue = settingValues["VIRTUAL_UNLOCK_FPS"].orEmpty(),
                            onUnlockValueChange = { saveSetting("VIRTUAL_UNLOCK_FPS", it) },
                        ) { saveSetting("GAME_FPS", it) }
                        lowLatencySwitch(
                            values = settingValues,
                            enabled = activeApp != null,
                            onSettingChange = { key, value -> saveSetting(key, value) },
                        )
                        frameBlendingSettings(
                            values = settingValues,
                            enabled = activeApp != null,
                            onSettingChange = { key, value -> saveSetting(key, value) },
                        )
                    }

                    GameSettingsSection.GRAPHICS -> {
                        upscalerSettings(
                            storedValue = settingValues[Upscaler.KEY].orEmpty(),
                            resolutionReduced = resolutionReduced(settingValues["SCREEN_RESOLUTION"].orEmpty(), screenOptions.nativeWidth, screenOptions.nativeHeight),
                            enabled = activeApp != null,
                        ) { saveSetting(Upscaler.KEY, it) }
                        textureQualitySettings(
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
                    }

                    GameSettingsSection.SCREEN -> {
                        resolutionSlider(
                            storedValue = settingValues["SCREEN_RESOLUTION"].orEmpty(),
                            nativeWidth = screenOptions.nativeWidth,
                            nativeHeight = screenOptions.nativeHeight,
                            onCustomClick = {
                                screenCustomField = "SCREEN_RESOLUTION"
                                screenCustomDraft = (settingValues["SCREEN_RESOLUTION"].orEmpty().takeUnless { it == "Default" || it == "Custom" } ?: settingValues["SCREEN_RESOLUTION_CUSTOM"].orEmpty())
                            },
                        ) { saveSetting("SCREEN_RESOLUTION", it) }
                        screenFpsSlider(
                            storedValue = settingValues["SCREEN_FPS"].orEmpty(),
                        ) { saveSetting("SCREEN_FPS", it) }
                        dpiSlider(
                            storedValue = settingValues["SCREEN_DPI"].orEmpty(),
                            onCustomClick = {
                                screenCustomField = "SCREEN_DPI"
                                screenCustomDraft = settingValues["SCREEN_DPI"].orEmpty().takeUnless { it == "Default" }.orEmpty()
                            },
                        ) { saveSetting("SCREEN_DPI", it) }
                        Text(stringResource(R.string.menu_counters), style = MaterialTheme.typography.titleMedium, color = MaterialTheme.colorScheme.primary, modifier = Modifier.padding(top = 8.dp))
                        overlayCounterSettings(settingValues, enabled = activeApp != null) { changes -> changes.forEach { (key, value) -> saveSetting(key, value) } }
                    }

                    GameSettingsSection.TOUCH -> {
                        touchSensitivitySettings(
                            values = settingValues,
                            enabled = activeApp != null,
                            onSettingChange = { key, value -> saveSetting(key, value) },
                        )
                    }

                    GameSettingsSection.MORE -> {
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
            if (settingsSection == GameSettingsSection.MORE) {
                // The app's own, open without a game too.
                settingsAction(Icons.Default.Settings, stringResource(R.string.menu_settings), onSettings)
                settingsAction(Icons.Default.PlayArrow, stringResource(R.string.menu_virtual_apps), onVirtualApps)
                settingsAction(Icons.Default.Code, stringResource(R.string.menu_source_code)) { openUrl(context, R.string.url_source_code) }
                settingsAction(Icons.Default.Favorite, stringResource(R.string.menu_donate)) { openUrl(context, R.string.url_donate) }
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
                        label = { Text(stringResource(R.string.prop_soc_model)) },
                        singleLine = true,
                        modifier = Modifier.fillMaxWidth(),
                    )
                    OutlinedTextField(
                        value = customCpuManufacturer,
                        onValueChange = { customCpuManufacturer = it },
                        label = { Text(stringResource(R.string.prop_soc_manufacturer)) },
                        placeholder = { Text(stringResource(R.string.gpu_vendor_example)) },
                        singleLine = true,
                        modifier = Modifier.fillMaxWidth().padding(top = 8.dp),
                    )
                    OutlinedTextField(
                        value = customCpuInfo,
                        onValueChange = { customCpuInfo = it },
                        label = { Text(stringResource(R.string.cpuinfo_path)) },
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
            Icon(Icons.Default.Refresh, contentDescription = stringResource(R.string.reset_value, label))
        }
    }
}

private fun isCustomGpuValue(value: String, gpuNames: List<String>): Boolean = value == "Custom" || (value.isNotBlank() && value != "Default" && value !in gpuNames)

// The virtual environment and the module's companion read cpuinfo_<package>
// whenever the profile sets prop>ro.soc.model. Recreate it when it is missing:
// from the bundled model with that SoC, or from the shared file older versions
// wrote in non-virtual mode.

private fun screenFieldLabel(key: String): Int = when (key) {
    "SCREEN_RESOLUTION" -> R.string.resolution_title
    "SCREEN_FPS" -> R.string.screen_fps_short
    else -> R.string.screen_dpi
}


private fun openUrl(context: Context, id: Int) {
    runCatching { context.startActivity(Intent(Intent.ACTION_VIEW, Uri.parse(context.getString(id)))) }
}
