package com.yassernull.rootgameturbo.ui.activities

import android.content.ClipData
import android.content.ClipboardManager
import android.content.Context
import android.content.Intent
import android.graphics.Point
import android.graphics.drawable.Drawable
import android.net.Uri
import android.os.Bundle
import android.system.Os
import android.view.Display
import android.view.WindowManager
import androidx.activity.ComponentActivity
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.compose.setContent
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.animation.AnimatedVisibility
import androidx.compose.animation.expandVertically
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.animation.shrinkVertically
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.wrapContentSize
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Add
import androidx.compose.material.icons.filled.ArrowDropDown
import androidx.compose.material.icons.filled.Code
import androidx.compose.material.icons.filled.Delete
import androidx.compose.material.icons.filled.Edit
import androidx.compose.material.icons.filled.Favorite
import androidx.compose.material.icons.filled.Menu
import androidx.compose.material.icons.filled.MoreVert
import androidx.compose.material.icons.filled.PlayArrow
import androidx.compose.material.icons.filled.Refresh
import androidx.compose.material.icons.filled.Settings
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.Button
import androidx.compose.material3.Checkbox
import androidx.compose.material3.DrawerValue
import androidx.compose.material3.DropdownMenu
import androidx.compose.material3.DropdownMenuItem
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.ModalDrawerSheet
import androidx.compose.material3.ModalNavigationDrawer
import androidx.compose.material3.NavigationDrawerItem
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Scaffold
import androidx.compose.material3.Switch
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.material3.TopAppBar
import androidx.compose.material3.rememberDrawerState
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import androidx.core.graphics.drawable.toBitmap
import com.yassernull.rootgameturbo.R
import com.yassernull.rootgameturbo.core.Preferences
import com.yassernull.rootgameturbo.core.Upscaler
import com.yassernull.rootgameturbo.core.VirtualAppLauncher
import com.yassernull.rootgameturbo.core.VirtualPermissionGate
import com.yassernull.rootgameturbo.core.VirtualSessionLog
import com.yassernull.rootgameturbo.core.shareVirtualDiagnostics
import com.yassernull.rootgameturbo.ui.components.DiagnosticText
import com.yassernull.rootgameturbo.ui.components.fpsCounterSettings
import com.yassernull.rootgameturbo.ui.components.frameBlendingSettings
import com.yassernull.rootgameturbo.ui.components.frameGenerationSettings
import com.yassernull.rootgameturbo.ui.components.gameFpsSlider
import com.yassernull.rootgameturbo.ui.components.motionBlurSettings
import com.yassernull.rootgameturbo.ui.components.msCounterSettings
import com.yassernull.rootgameturbo.ui.components.resolutionReduced
import com.yassernull.rootgameturbo.ui.components.resolutionSlider
import com.yassernull.rootgameturbo.ui.components.screenFpsSlider
import com.yassernull.rootgameturbo.ui.components.textureQualitySettings
import com.yassernull.rootgameturbo.ui.components.touchSensitivitySettings
import com.yassernull.rootgameturbo.ui.components.upscalerSettings
import com.yassernull.rootgameturbo.ui.components.virtualCrashDialog
import com.yassernull.rootgameturbo.ui.theme.rootGameTurboTheme
import com.yassernull.rootgameturbo.utils.LocaleHelper
import com.yassernull.rootgameturbo.utils.applyStatusBarColor
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import org.json.JSONObject
import java.io.File
import java.util.Locale
import java.util.Properties

private data class InstalledApp(val packageName: String, val label: String, val icon: Drawable)

private const val MAX_LSFG_DLL_BYTES = 32 * 1024 * 1024L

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
        currentVirtualMode = getSharedPreferences("null_game_turbo", Context.MODE_PRIVATE).getBoolean("virtual_mode_enabled", false)
        super.onCreate(savedInstanceState)
        virtualPermissionGate = VirtualPermissionGate(this)
        setContent {
            rootGameTurboTheme {
                applyStatusBarColor(MaterialTheme.colorScheme.surface)
                mainScreen(
                    onSettings = { startActivity(Intent(this, SettingsActivity::class.java)) },
                    onVirtualApps = { startActivity(Intent(this, VirtualAppsActivity::class.java)) },
                    onCheckModule = { onResult -> checkModule(onResult) },
                    onLaunchVirtualApp = { packageName, onReady, onError ->
                        virtualPermissionGate.request(packageName, onReady, onError)
                    },
                    onShareDiagnostics = { shareVirtualDiagnostics(this) },
                )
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
        val virtualMode = getSharedPreferences("null_game_turbo", Context.MODE_PRIVATE).getBoolean("virtual_mode_enabled", false)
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

    private fun checkModule(onResult: (Boolean) -> Unit) {
        Thread {
            val installed = runCatching {
                ProcessBuilder(
                    "su",
                    "-c",
                    "test -d /data/adb/modules/zygisk-next-module-test && test ! -f /data/adb/modules/zygisk-next-module-test/disable",
                ).start().waitFor() == 0
            }.getOrDefault(false)
            runOnUiThread { onResult(installed) }
        }.start()
    }
}

@OptIn(ExperimentalMaterial3Api::class)
@Composable
private fun mainScreen(
    onSettings: () -> Unit,
    onVirtualApps: () -> Unit,
    onCheckModule: (onResult: (Boolean) -> Unit) -> Unit,
    onLaunchVirtualApp: (String, () -> Unit, (String) -> Unit) -> Unit,
    onShareDiagnostics: () -> Unit,
) {
    val context = LocalContext.current
    val prefs = remember { context.getSharedPreferences("null_game_turbo", Context.MODE_PRIVATE) }
    var selected by remember { mutableStateOf(prefs.getStringSet("selected_apps", emptySet()).orEmpty().toSet()) }
    var activePackage by remember {
        val saved = prefs.getString("active_package", null)
        mutableStateOf(saved?.takeIf { it in selected } ?: selected.sorted().firstOrNull())
    }
    val drawerState = rememberDrawerState(DrawerValue.Closed)
    val scope = rememberCoroutineScope()
    var showPicker by remember { mutableStateOf(false) }
    var showModuleMissingDialog by remember { mutableStateOf(false) }
    var virtualAppStarting by remember { mutableStateOf(false) }
    var virtualAppError by remember { mutableStateOf<String?>(null) }
    var sessionLog by remember { mutableStateOf<String?>(null) }
    val virtualMode = prefs.getBoolean("virtual_mode_enabled", false)
    var menuOpen by remember { mutableStateOf(false) }
    var pending by remember { mutableStateOf(emptySet<String>()) }
    var appSearch by remember { mutableStateOf("") }
    val apps = remember { loadApps(context) }
    val gpuConfigOptions = remember { loadGpuConfigOptions(context) }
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
    var importingDll by remember { mutableStateOf(false) }
    var dllImportResult by remember { mutableStateOf<Boolean?>(null) }
    val dllPicker = rememberLauncherForActivityResult(ActivityResultContracts.OpenDocument()) { uri ->
        val targetPackage = activePackage
        if (uri != null && targetPackage != null) {
            val targetEnabled = enabled
            importingDll = true
            dllImportResult = null
            scope.launch {
                val importedPath = runCatching {
                    withContext(Dispatchers.IO) { importLsfgDll(context, uri, targetPackage) }
                }.getOrNull()
                if (importedPath != null) {
                    if (activePackage == targetPackage) {
                        saveSetting("LSFG_DLL_PATH", importedPath)
                    } else {
                        writeAppConfig(context, targetPackage, targetEnabled, mapOf("LSFG_DLL_PATH" to importedPath))
                    }
                    dllImportResult = true
                } else {
                    dllImportResult = false
                }
                importingDll = false
            }
        }
    }

    LaunchedEffect(Unit) {
        onCheckModule { installed -> showModuleMissingDialog = !installed && !virtualMode }
    }

    sessionLog?.let { log ->
        AlertDialog(
            onDismissRequest = { sessionLog = null },
            title = { Text(stringResource(R.string.virtual_session_log)) },
            text = { DiagnosticText(log.ifBlank { "No session log yet." }) },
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

    ModalNavigationDrawer(
        drawerState = drawerState,
        gesturesEnabled = true,
        drawerContent = {
            ModalDrawerSheet(modifier = Modifier.width(230.dp)) {
                Text(stringResource(R.string.selected_apps), style = MaterialTheme.typography.titleLarge, modifier = Modifier.padding(20.dp))
                LazyColumn(Modifier.weight(1f)) {
                    items(apps.filter { it.packageName in selected }, key = { it.packageName }) { app ->
                        NavigationDrawerItem(label = { Text(app.label) }, selected = app.packageName == activePackage, onClick = {
                            activePackage = app.packageName
                            prefs.edit().putString("active_package", app.packageName).apply()
                            scope.launch { drawerState.close() }
                        }, icon = { appIcon(app) }, modifier = Modifier.padding(horizontal = 12.dp))
                    }
                }
                HorizontalDivider()
                NavigationDrawerItem(
                    label = { Text(stringResource(R.string.add_apps)) },
                    selected = false,
                    onClick = {
                        pending = selected
                        appSearch = ""
                        showPicker = true
                    },
                    icon = { Icon(Icons.Default.Add, null) },
                    modifier = Modifier.padding(12.dp),
                )
            }
        },
    ) {
        Scaffold(topBar = {
            TopAppBar(
                title = {
                    Row(verticalAlignment = Alignment.CenterVertically) {
                        activeApp?.let {
                            appIcon(it, 36.dp)
                            Spacer(Modifier.width(10.dp))
                        }
                        Column {
                            Text(activeApp?.label ?: stringResource(R.string.app_name), style = MaterialTheme.typography.titleMedium)
                            activeApp?.let { Text(it.packageName, style = MaterialTheme.typography.labelSmall, color = MaterialTheme.colorScheme.onSurfaceVariant) }
                        }
                    }
                },
                navigationIcon = {
                    IconButton(onClick = { scope.launch { drawerState.open() } }) { Icon(Icons.Default.Menu, contentDescription = stringResource(R.string.selected_apps)) }
                },
                actions = {
                    if (activeApp != null && !virtualMode) {
                        Switch(
                            checked = enabled,
                            onCheckedChange = {
                                enabled = it
                                writeAppConfig(context, activeApp.packageName, enabled, emptyMap())
                            },
                        )
                    }
                    Box {
                        IconButton(onClick = { menuOpen = true }) { Icon(Icons.Default.MoreVert, contentDescription = "Menu") }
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
                if (virtualMode) {
                    if (activeApp != null) {
                        Text("Device", style = MaterialTheme.typography.titleLarge, color = MaterialTheme.colorScheme.primary, modifier = Modifier.padding(bottom = 12.dp))
                        configDropdownRow(
                            label = "Device Module",
                            value = selectedDeviceModule(settingValues, gpuConfigOptions.deviceModules),
                            options = listOf("Default", "Custom") + gpuConfigOptions.deviceModules.map { it.name },
                            dividerAfterFirst = true,
                            onCustomOptionClick = {
                                val currentProps = readDeviceModuleProps(context, activeApp.packageName)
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
                    if (activeApp != null) {
                        Text("CPU", style = MaterialTheme.typography.titleLarge, color = MaterialTheme.colorScheme.primary, modifier = Modifier.padding(top = 12.dp, bottom = 12.dp))
                        val storedSocModel = settingValues["prop>ro.soc.model"].orEmpty()
                        val selectedCpuModel = when {
                            storedSocModel.isBlank() -> "Default"
                            gpuConfigOptions.cpuModels.any { it.socModel == storedSocModel } -> gpuConfigOptions.cpuModels.first { it.socModel == storedSocModel }.name
                            else -> "Custom"
                        }
                        configDropdownRow(
                            label = "CPU Model",
                            value = selectedCpuModel,
                            options = listOf("Default", "Custom") + gpuConfigOptions.cpuModels.map { it.name },
                            dividerAfterFirst = true,
                            onCustomOptionClick = {
                                val knownModel = gpuConfigOptions.cpuModels.firstOrNull { it.socModel == storedSocModel }
                                customCpuModel = storedSocModel.takeUnless { it.isBlank() || knownModel != null }.orEmpty()
                                customCpuManufacturer = settingValues["prop>ro.soc.manufacturer"].orEmpty().ifBlank { knownModel?.socManufacturer.orEmpty() }
                                customCpuInfo = readCpuInfo(context, activeApp.packageName)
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
                    }
                    Text("Gpu Settings", style = MaterialTheme.typography.titleLarge, color = MaterialTheme.colorScheme.primary, modifier = Modifier.padding(bottom = 12.dp))
                    configDropdownRow(
                        label = "Gpu Name",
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
                        label = "Gpu Vendor",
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
                        Text("Advanced Gpu Settings", style = MaterialTheme.typography.titleMedium, modifier = Modifier.weight(1f))
                        Switch(checked = advancedGpuSettings, onCheckedChange = { advancedGpuSettings = it })
                    }
                    AnimatedVisibility(
                        visible = advancedGpuSettings,
                        enter = expandVertically() + fadeIn(),
                        exit = shrinkVertically() + fadeOut(),
                    ) {
                        Column {
                            configDropdownRow("Gpu Type", settingValues["GPU_TYPE"].orEmpty(), gpuConfigOptions.gpuTypes, dividerAfterFirst = true) { saveSetting("GPU_TYPE", it) }
                            configTextRow("Vendor ID", settingValues["VENDOR_ID"].orEmpty(), "") { saveSetting("VENDOR_ID", it) }
                            configTextRow("Device ID", settingValues["DEVICE_ID"].orEmpty(), "") { saveSetting("DEVICE_ID", it) }
                            configDropdownRow("OpenGL ES Version", settingValues["OPENGL_ES_VERSION"].orEmpty(), gpuConfigOptions.openGlEsVersions, dividerAfterFirst = true) { saveSetting("OPENGL_ES_VERSION", it) }
                            configDropdownRow("Vulkan Version", settingValues["VULKAN_VERSION"].orEmpty(), gpuConfigOptions.vulkanVersions, dividerAfterFirst = true) { saveSetting("VULKAN_VERSION", it) }
                            configDropdownRow("GLSL Version", settingValues["GLSL_VERSION"].orEmpty(), gpuConfigOptions.glslVersions, dividerAfterFirst = true) { saveSetting("GLSL_VERSION", it) }
                            configDropdownRow("EGL Version", settingValues["EGL_VERSION"].orEmpty(), gpuConfigOptions.eglVersions, dividerAfterFirst = true) { saveSetting("EGL_VERSION", it) }
                            configTextRow("Driver Version", settingValues["DRIVER_VERSION"].orEmpty(), "") { saveSetting("DRIVER_VERSION", it) }
                            configTextRow("Driver Name", settingValues["DRIVER_NAME"].orEmpty(), "") { saveSetting("DRIVER_NAME", it) }
                            configTextRow("Driver Info", settingValues["DRIVER_INFO"].orEmpty(), "") { saveSetting("DRIVER_INFO", it) }
                        }
                    }

                    Spacer(Modifier.size(20.dp))
                    Text("Graphics", style = MaterialTheme.typography.titleLarge, color = MaterialTheme.colorScheme.primary, modifier = Modifier.padding(bottom = 12.dp))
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
                    Text("Screen", style = MaterialTheme.typography.titleLarge, color = MaterialTheme.colorScheme.primary, modifier = Modifier.padding(bottom = 12.dp))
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
                        "Dots Per Inch (DPI)",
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
                            Text("Screen Modes", style = MaterialTheme.typography.titleMedium)
                            if (firstScreenMode.isNotBlank()) {
                                Text(firstScreenMode, style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.onSurfaceVariant)
                            }
                        }
                        IconButton(onClick = openScreenModes) {
                            Icon(Icons.Default.Edit, contentDescription = "Edit Screen Modes")
                        }
                    }

                    Spacer(Modifier.size(20.dp))
                    Text("Touch", style = MaterialTheme.typography.titleLarge, color = MaterialTheme.colorScheme.primary, modifier = Modifier.padding(bottom = 12.dp))
                    touchSensitivitySettings(
                        values = settingValues,
                        enabled = activeApp != null,
                        onSettingChange = { key, value -> saveSetting(key, value) },
                    )

                    frameGenerationSettings(
                        values = settingValues,
                        virtualMode = true,
                        enabled = activeApp != null,
                        onSettingChange = { key, value -> saveSetting(key, value) },
                    )

                    motionBlurSettings(
                        values = settingValues,
                        enabled = activeApp != null,
                        showRestartHint = true,
                        onSettingChange = { key, value -> saveSetting(key, value) },
                    )

                    Button(
                        enabled = activeApp != null && !virtualAppStarting,
                        onClick = {
                            val packageName = activeApp?.packageName ?: return@Button
                            virtualAppStarting = true
                            virtualAppError = null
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
                        },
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
                } else if (activeApp != null) {
                    Text("Device", style = MaterialTheme.typography.titleLarge, color = MaterialTheme.colorScheme.primary, modifier = Modifier.padding(bottom = 12.dp))
                    configDropdownRow(
                        label = "Device Module",
                        value = selectedDeviceModule(settingValues, gpuConfigOptions.deviceModules),
                        options = listOf("Default", "Custom") + gpuConfigOptions.deviceModules.map { it.name },
                        dividerAfterFirst = true,
                        onCustomOptionClick = {
                            val currentProps = readDeviceModuleProps(context, activeApp.packageName)
                            customDeviceValues = customDevicePropKeys.associateWith { currentProps[it].orEmpty() }
                            showCustomDeviceDialog = true
                        },
                        onSelect = { moduleName ->
                            if (moduleName == "Default") {
                                saveDeviceModule(emptyMap())
                            } else {
                                gpuConfigOptions.deviceModules.firstOrNull { it.name == moduleName }?.let { module ->
                                    saveDeviceModule(module.props)
                                }
                            }
                        },
                    )
                    Text("Cpu", style = MaterialTheme.typography.titleLarge, color = MaterialTheme.colorScheme.primary, modifier = Modifier.padding(top = 12.dp, bottom = 12.dp))
                    val storedSocModel = settingValues["prop>ro.soc.model"].orEmpty()
                    val selectedCpuModel = when {
                        storedSocModel.isBlank() -> "Default"
                        gpuConfigOptions.cpuModels.any { it.socModel == storedSocModel } -> gpuConfigOptions.cpuModels.first { it.socModel == storedSocModel }.name
                        else -> "Custom"
                    }
                    configDropdownRow(
                        label = "Cpu Model",
                        value = selectedCpuModel,
                        options = listOf("Default", "Custom") + gpuConfigOptions.cpuModels.map { it.name },
                        dividerAfterFirst = true,
                        onCustomOptionClick = {
                            val knownModel = gpuConfigOptions.cpuModels.firstOrNull { it.socModel == storedSocModel }
                            customCpuModel = storedSocModel.takeUnless { it.isBlank() || knownModel != null }.orEmpty()
                            customCpuManufacturer = settingValues["prop>ro.soc.manufacturer"].orEmpty().ifBlank { knownModel?.socManufacturer.orEmpty() }
                            customCpuInfo = readCpuInfo(context)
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
                    configDropdownRow(
                        label = "Cpu Governor",
                        value = settingValues["CPU_GOVERNOR"].orEmpty().ifBlank { "Default" },
                        options = listOf("Default") + cpuTuningOptions.governors,
                        dividerAfterFirst = true,
                        onSelect = { saveSetting("CPU_GOVERNOR", it) },
                    )
                    configDropdownRow(
                        label = "Cpu Min Frequency",
                        value = settingValues["CPU_MIN_FREQUENCY"].orEmpty().ifBlank { "Default" },
                        options = listOf("Default") + cpuTuningOptions.frequencies,
                        dividerAfterFirst = true,
                        onSelect = { saveSetting("CPU_MIN_FREQUENCY", it) },
                    )
                    configDropdownRow(
                        label = "Cpu Max Frequency",
                        value = settingValues["CPU_MAX_FREQUENCY"].orEmpty().ifBlank { "Default" },
                        options = listOf("Default") + cpuTuningOptions.frequencies,
                        dividerAfterFirst = true,
                        onSelect = { saveSetting("CPU_MAX_FREQUENCY", it) },
                    )
                    Text("Gpu Settings", style = MaterialTheme.typography.titleLarge, color = MaterialTheme.colorScheme.primary, modifier = Modifier.padding(bottom = 12.dp))
                    Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
                        Column(Modifier.weight(1f)) {
                            Text("Gpu Name", style = MaterialTheme.typography.titleMedium)
                            val chosenGpu = gpuName
                            if (!chosenGpu.isNullOrBlank()) {
                                Text(chosenGpu, style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.onSurfaceVariant)
                            }
                        }
                        Box(Modifier.wrapContentSize(Alignment.TopEnd)) {
                            IconButton(onClick = {
                                if (gpuOptions.isEmpty()) gpuOptions = gpuConfigOptions.gpuNames
                                gpuMenuOpen = true
                            }) {
                                Icon(Icons.Default.ArrowDropDown, contentDescription = "Select Gpu")
                            }
                            DropdownMenu(expanded = gpuMenuOpen, onDismissRequest = { gpuMenuOpen = false }) {
                                DropdownMenuItem(
                                    modifier = if (gpuName == "Default") Modifier.background(MaterialTheme.colorScheme.secondaryContainer) else Modifier,
                                    text = { Text("Default", color = if (gpuName == "Default") MaterialTheme.colorScheme.onSecondaryContainer else MaterialTheme.colorScheme.onSurface) },
                                    onClick = {
                                        gpuName = "Default"
                                        saveSetting("GPU_NAME", gpuName)
                                        gpuMenuOpen = false
                                    },
                                )
                                DropdownMenuItem(
                                    modifier = if (isCustomGpuValue(gpuName, gpuConfigOptions.gpuNames)) Modifier.background(MaterialTheme.colorScheme.secondaryContainer) else Modifier,
                                    text = { Text("Custom", color = if (isCustomGpuValue(gpuName, gpuConfigOptions.gpuNames)) MaterialTheme.colorScheme.onSecondaryContainer else MaterialTheme.colorScheme.onSurface) },
                                    trailingIcon = { Icon(Icons.Default.Edit, contentDescription = "Edit custom Gpu") },
                                    onClick = {
                                        previousGpuName = gpuName ?: "Default"
                                        customGpuName = if (isCustomGpuValue(gpuName, gpuConfigOptions.gpuNames)) gpuName else ""
                                        gpuMenuOpen = false
                                        showCustomDialog = true
                                    },
                                )
                                HorizontalDivider()
                                Column(
                                    Modifier.heightIn(max = 360.dp)
                                        .verticalScroll(rememberScrollState()),
                                ) {
                                    gpuOptions.forEach { option ->
                                        DropdownMenuItem(
                                            modifier = if (gpuName == option) Modifier.background(MaterialTheme.colorScheme.secondaryContainer) else Modifier,
                                            text = { Text(option, color = if (gpuName == option) MaterialTheme.colorScheme.onSecondaryContainer else MaterialTheme.colorScheme.onSurface) },
                                            onClick = {
                                                gpuName = option
                                                saveSetting("GPU_NAME", option)
                                                gpuMenuOpen = false
                                            },
                                        )
                                    }
                                }
                            }
                        }
                    }
                    configDropdownRow(
                        label = "Gpu Vendor",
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
                        Text("Advanced Gpu Settings", style = MaterialTheme.typography.titleMedium, modifier = Modifier.weight(1f))
                        Switch(checked = advancedGpuSettings, onCheckedChange = { advancedGpuSettings = it })
                    }
                    AnimatedVisibility(
                        visible = advancedGpuSettings,
                        enter = expandVertically() + fadeIn(),
                        exit = shrinkVertically() + fadeOut(),
                    ) {
                        Column {
                            configDropdownRow("Gpu Type", settingValues["GPU_TYPE"].orEmpty(), gpuConfigOptions.gpuTypes, dividerAfterFirst = true) { saveSetting("GPU_TYPE", it) }
                            configTextRow("Vendor ID", settingValues["VENDOR_ID"].orEmpty(), "") { saveSetting("VENDOR_ID", it) }
                            configTextRow("Device ID", settingValues["DEVICE_ID"].orEmpty(), "") { saveSetting("DEVICE_ID", it) }
                            configDropdownRow("OpenGL ES Version", settingValues["OPENGL_ES_VERSION"].orEmpty(), gpuConfigOptions.openGlEsVersions, dividerAfterFirst = true) { saveSetting("OPENGL_ES_VERSION", it) }
                            configDropdownRow("Vulkan Version", settingValues["VULKAN_VERSION"].orEmpty(), gpuConfigOptions.vulkanVersions, dividerAfterFirst = true) { saveSetting("VULKAN_VERSION", it) }
                            configDropdownRow("GLSL Version", settingValues["GLSL_VERSION"].orEmpty(), gpuConfigOptions.glslVersions, dividerAfterFirst = true) { saveSetting("GLSL_VERSION", it) }
                            configDropdownRow("EGL Version", settingValues["EGL_VERSION"].orEmpty(), gpuConfigOptions.eglVersions, dividerAfterFirst = true) { saveSetting("EGL_VERSION", it) }
                            configTextRow("Driver Version", settingValues["DRIVER_VERSION"].orEmpty(), "") { saveSetting("DRIVER_VERSION", it) }
                            configTextRow("Driver Name", settingValues["DRIVER_NAME"].orEmpty(), "") { saveSetting("DRIVER_NAME", it) }
                            configTextRow("Driver Info", settingValues["DRIVER_INFO"].orEmpty(), "") { saveSetting("DRIVER_INFO", it) }
                        }
                    }

                    Spacer(Modifier.size(20.dp))
                    Text("Graphics", style = MaterialTheme.typography.titleLarge, color = MaterialTheme.colorScheme.primary, modifier = Modifier.padding(bottom = 12.dp))
                    gameFpsSlider(
                        storedValue = settingValues["GAME_FPS"].orEmpty(),
                        enabled = activeApp != null,
                    ) { saveSetting("GAME_FPS", it) }

                    Spacer(Modifier.size(20.dp))
                    Text("Screen", style = MaterialTheme.typography.titleLarge, color = MaterialTheme.colorScheme.primary, modifier = Modifier.padding(bottom = 12.dp))
                    resolutionSlider(
                        storedValue = settingValues["SCREEN_RESOLUTION"].orEmpty(),
                        nativeWidth = screenOptions.nativeWidth,
                        nativeHeight = screenOptions.nativeHeight,
                        onCustomClick = {
                            screenCustomField = "SCREEN_RESOLUTION"
                            screenCustomDraft = (settingValues["SCREEN_RESOLUTION"].orEmpty().takeUnless { it == "Default" || it == "Custom" } ?: settingValues["SCREEN_RESOLUTION_CUSTOM"].orEmpty())
                        },
                    ) { saveSetting("SCREEN_RESOLUTION", it) }
                    screenFpsSlider(settingValues["SCREEN_FPS"].orEmpty()) { saveSetting("SCREEN_FPS", it) }
                    configDropdownRow(
                        "Dots Per Inch (DPI)",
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
                            Text("Screen Modes", style = MaterialTheme.typography.titleMedium)
                            if (firstScreenMode.isNotBlank()) {
                                Text(firstScreenMode, style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.onSurfaceVariant)
                            }
                        }
                        IconButton(onClick = openScreenModes) {
                            Icon(Icons.Default.Edit, contentDescription = "Edit Screen Modes")
                        }
                    }

                    frameGenerationSettings(
                        values = settingValues,
                        virtualMode = false,
                        onSettingChange = { key, value -> saveSetting(key, value) },
                    )

                    Spacer(Modifier.size(20.dp))
                    Text(stringResource(R.string.lsfg_settings_title), style = MaterialTheme.typography.titleLarge, color = MaterialTheme.colorScheme.primary, modifier = Modifier.padding(bottom = 12.dp))
                    Text(stringResource(R.string.lsfg_settings_restart_note), style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.onSurfaceVariant, modifier = Modifier.padding(bottom = 8.dp))
                    configDropdownRow(
                        label = stringResource(R.string.lsfg_backend),
                        value = settingValues["FRAMEGEN_BACKEND"].orEmpty().ifBlank { "Default" }.let { if (it.equals("lsfg", true)) "LSFG" else it.replaceFirstChar(Char::uppercase) },
                        options = listOf("Default", "LSFG", "Legacy", "Off"),
                        dividerAfterFirst = true,
                        onSelect = { saveSetting("FRAMEGEN_BACKEND", it) },
                    )
                    configDropdownRow(
                        label = stringResource(R.string.lsfg_generation_level),
                        value = settingValues["FRAMEGEN_LEVEL"].orEmpty().ifBlank { "Default" }.let {
                            when {
                                it.equals("Default", true) -> "Default"
                                it.startsWith("x", true) -> it.lowercase()
                                else -> "x$it"
                            }
                        },
                        options = listOf("Default") + (1..16).map { "x$it" },
                        dividerAfterFirst = true,
                        onSelect = { saveSetting("FRAMEGEN_LEVEL", it) },
                    )
                    configTextRow(
                        label = stringResource(R.string.lsfg_fps_limit),
                        value = settingValues["FPS_LIMIT"].orEmpty(),
                        defaultValue = "",
                        isUint32 = true,
                        onValueChange = { saveSetting("FPS_LIMIT", it) },
                    )
                    configTextRow(
                        label = stringResource(R.string.lsfg_dll_path),
                        value = settingValues["LSFG_DLL_PATH"].orEmpty(),
                        defaultValue = "",
                        onValueChange = { saveSetting("LSFG_DLL_PATH", it) },
                    )
                    Button(onClick = { dllPicker.launch(arrayOf("*/*")) }, enabled = !importingDll) {
                        Text(stringResource(if (importingDll) R.string.lsfg_dll_uploading else R.string.lsfg_dll_upload))
                    }
                    dllImportResult?.let { imported ->
                        Text(
                            stringResource(if (imported) R.string.lsfg_dll_uploaded else R.string.lsfg_dll_upload_failed),
                            color = if (imported) MaterialTheme.colorScheme.primary else MaterialTheme.colorScheme.error,
                            style = MaterialTheme.typography.bodySmall,
                        )
                    }
                    configTextRow(
                        label = stringResource(R.string.lsfg_flow_scale),
                        value = settingValues["LSFG_FLOW_SCALE"].orEmpty(),
                        defaultValue = "",
                        onValueChange = { saveSetting("LSFG_FLOW_SCALE", it) },
                    )
                    configBooleanOverrideRow(stringResource(R.string.lsfg_performance), settingValues["LSFG_PERFORMANCE"].orEmpty()) { saveBooleanOverride("LSFG_PERFORMANCE", it) }
                    configBooleanOverrideRow(stringResource(R.string.lsfg_fp16), settingValues["LSFG_FP16"].orEmpty()) { saveBooleanOverride("LSFG_FP16", it) }
                    configBooleanOverrideRow(stringResource(R.string.lsfg_hdr), settingValues["LSFG_HDR"].orEmpty()) { saveBooleanOverride("LSFG_HDR", it) }
                    configBooleanOverrideRow(stringResource(R.string.lsfg_adaptive), settingValues["LSFG_ADAPTIVE"].orEmpty()) { saveBooleanOverride("LSFG_ADAPTIVE", it) }
                    configBooleanOverrideRow(stringResource(R.string.lsfg_log_stats), settingValues["LSFG_LOG_STATS"].orEmpty()) { saveBooleanOverride("LSFG_LOG_STATS", it) }
                    configTextRow(
                        label = stringResource(R.string.lsfg_memory_mib),
                        value = settingValues["LSFG_MEMORY_MIB"].orEmpty(),
                        defaultValue = "",
                        isUint32 = true,
                        onValueChange = { saveSetting("LSFG_MEMORY_MIB", it) },
                    )
                }
            }
        }
    }

    if (showCustomCpuDialog && activeApp != null) {
        AlertDialog(
            onDismissRequest = { showCustomCpuDialog = false },
            title = { Text("Custom Cpu Model") },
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
                        placeholder = { Text("مثال: Qualcomm") },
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
                }) { Text("Save") }
            },
            dismissButton = { TextButton(onClick = { showCustomCpuDialog = false }) { Text("Close") } },
        )
    }

    if (showCustomDialog && activeApp != null) {
        AlertDialog(
            onDismissRequest = {
                gpuName = previousGpuName
                showCustomDialog = false
            },
            title = { Text("Custom Gpu Name") },
            text = {
                OutlinedTextField(
                    value = customGpuName,
                    onValueChange = { customGpuName = it },
                    label = { Text("Gpu Name") },
                    singleLine = true,
                )
            },
            confirmButton = {
                TextButton(onClick = {
                    gpuName = customGpuName
                    prefs.edit().remove("gpu_custom_name_${activeApp.packageName}").apply()
                    saveSetting("GPU_NAME", customGpuName)
                    showCustomDialog = false
                }) { Text("Save") }
            },
            dismissButton = {
                TextButton(onClick = {
                    gpuName = previousGpuName
                    showCustomDialog = false
                }) { Text("Close") }
            },
        )
    }

    if (showCustomVendorDialog && activeApp != null) {
        AlertDialog(
            onDismissRequest = { showCustomVendorDialog = false },
            title = { Text("Custom Gpu Vendor") },
            text = {
                OutlinedTextField(
                    value = customVendorDraft,
                    onValueChange = { customVendorDraft = it },
                    label = { Text("Gpu Vendor") },
                    singleLine = true,
                )
            },
            confirmButton = {
                TextButton(onClick = {
                    saveSetting("GPU_VENDOR", customVendorDraft)
                    showCustomVendorDialog = false
                }) { Text("Save") }
            },
            dismissButton = { TextButton(onClick = { showCustomVendorDialog = false }) { Text("Close") } },
        )
    }

    screenCustomField?.let { field ->
        AlertDialog(
            onDismissRequest = { screenCustomField = null },
            title = { Text("Custom ${screenFieldLabel(field)}") },
            text = {
                OutlinedTextField(
                    value = screenCustomDraft,
                    onValueChange = { screenCustomDraft = it },
                    label = { Text(screenFieldLabel(field)) },
                    singleLine = true,
                )
            },
            confirmButton = {
                TextButton(onClick = {
                    saveSetting(field, screenCustomDraft)
                    screenCustomField = null
                }) { Text("Save") }
            },
            dismissButton = { TextButton(onClick = { screenCustomField = null }) { Text("Close") } },
        )
    }

    if (showScreenModesDialog) {
        AlertDialog(
            onDismissRequest = { showScreenModesDialog = false },
            title = { Text("Screen Modes") },
            text = {
                Column(Modifier.heightIn(max = 480.dp).verticalScroll(rememberScrollState())) {
                    screenModesDraft.forEachIndexed { index, parts ->
                        Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
                            OutlinedTextField(
                                value = parts.height,
                                onValueChange = { updated -> screenModesDraft = screenModesDraft.toMutableList().also { it[index] = parts.copy(height = updated) } },
                                label = { Text("Height", style = MaterialTheme.typography.labelSmall) },
                                keyboardOptions = KeyboardOptions(keyboardType = KeyboardType.Number),
                                singleLine = true,
                                modifier = Modifier.width(72.dp),
                            )
                            Spacer(Modifier.width(4.dp))
                            OutlinedTextField(
                                value = parts.width,
                                onValueChange = { updated -> screenModesDraft = screenModesDraft.toMutableList().also { it[index] = parts.copy(width = updated) } },
                                label = { Text("Width", style = MaterialTheme.typography.labelSmall) },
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
                                Icon(Icons.Default.Delete, contentDescription = "Delete screen mode")
                            }
                        }
                        Spacer(Modifier.size(8.dp))
                    }
                    TextButton(onClick = { screenModesDraft = screenModesDraft + ScreenModeParts("", "", "") }) { Text("+") }
                }
            },
            confirmButton = {
                Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceBetween) {
                    TextButton(onClick = { screenModesDraft = screenOptions.modes.map(::parseScreenMode) }) { Text("Reset") }
                    TextButton(onClick = { showScreenModesDialog = false }) { Text("Close") }
                    TextButton(onClick = {
                        saveSetting("SCREEN_MODES", screenModesDraft.joinToString(",") { it.toConfigString() })
                        showScreenModesDialog = false
                    }) { Text("Save") }
                }
            },
        )
    }

    screenModeToDelete?.let { index ->
        AlertDialog(
            onDismissRequest = { screenModeToDelete = null },
            title = { Text("Delete screen mode?") },
            text = { Text("Do you want to delete this screen mode?") },
            confirmButton = {
                TextButton(onClick = {
                    screenModesDraft = screenModesDraft.filterIndexed { row, _ -> row != index }
                    screenModeToDelete = null
                }) { Text("Delete") }
            },
            dismissButton = { TextButton(onClick = { screenModeToDelete = null }) { Text("Cancel") } },
        )
    }

    if (showCustomDeviceDialog && activeApp != null) {
        AlertDialog(
            onDismissRequest = { showCustomDeviceDialog = false },
            title = { Text("Set Props") },
            text = {
                Column(Modifier.heightIn(max = 480.dp).verticalScroll(rememberScrollState())) {
                    customDevicePropKeys.forEach { propName ->
                        Column(Modifier.fillMaxWidth().padding(vertical = 4.dp)) {
                            Text(propName, style = MaterialTheme.typography.labelMedium)
                            OutlinedTextField(
                                value = customDeviceValues[propName].orEmpty(),
                                onValueChange = { value -> customDeviceValues = customDeviceValues + (propName to value) },
                                label = { Text("Value") },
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
                }) { Text("Save") }
            },
            dismissButton = { TextButton(onClick = { showCustomDeviceDialog = false }) { Text("Close") } },
        )
    }

    if (showPicker) {
        AlertDialog(
            onDismissRequest = { showPicker = false },
            title = { Text(stringResource(R.string.choose_apps)) },
            text = {
                Column {
                    OutlinedTextField(
                        value = appSearch,
                        onValueChange = { appSearch = it },
                        label = { Text(stringResource(R.string.search_apps)) },
                        singleLine = true,
                        modifier = Modifier.fillMaxWidth(),
                    )
                    val matchingApps = apps.filter {
                        it.label.contains(appSearch, ignoreCase = true) || it.packageName.contains(appSearch, ignoreCase = true)
                    }
                    LazyColumn(Modifier.heightIn(max = 420.dp)) {
                        items(matchingApps, key = { it.packageName }) { app ->
                            Row(Modifier.fillMaxWidth().clickable { pending = if (app.packageName in pending) pending - app.packageName else pending + app.packageName }.padding(vertical = 8.dp), verticalAlignment = Alignment.CenterVertically) {
                                Checkbox(checked = app.packageName in pending, onCheckedChange = { checked -> pending = if (checked) pending + app.packageName else pending - app.packageName })
                                appIcon(app)
                                Text(app.label, modifier = Modifier.padding(start = 8.dp))
                            }
                        }
                    }
                }
            },
            confirmButton = {
                TextButton(onClick = {
                    selected = pending
                    if (activePackage !in pending) activePackage = pending.sorted().firstOrNull()
                    prefs.edit().putStringSet("selected_apps", selected).putString("active_package", activePackage).apply()
                    showPicker = false
                }) { Text(stringResource(R.string.action_save)) }
            },
            dismissButton = { TextButton(onClick = { showPicker = false }) { Text(stringResource(R.string.action_cancel)) } },
        )
    }

    if (showModuleMissingDialog) {
        AlertDialog(
            onDismissRequest = { showModuleMissingDialog = false },
            title = { Text(stringResource(R.string.module_missing_title), color = Color.White) },
            text = { Text(stringResource(R.string.module_missing_message), color = Color.White) },
            confirmButton = {
                TextButton(
                    onClick = { showModuleMissingDialog = false },
                    colors = androidx.compose.material3.ButtonDefaults.textButtonColors(contentColor = Color.White),
                ) {
                    Text(stringResource(R.string.action_ok))
                }
            },
            containerColor = Color(0xFFB3261E),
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

    val virtual = context.getSharedPreferences("null_game_turbo", Context.MODE_PRIVATE).getBoolean("virtual_mode_enabled", false)
    val cpuInfoFile = File(File(context.filesDir, "config"), if (virtual) "cpuinfo_$packageName" else "cpuinfo")
    cpuInfoFile.parentFile?.mkdirs()
    cpuInfoFile.writeText(cpuInfo)
}

private fun readCpuInfo(context: Context, packageName: String? = null): String = runCatching {
    val virtual = context.getSharedPreferences("null_game_turbo", Context.MODE_PRIVATE).getBoolean("virtual_mode_enabled", false)
    File(File(context.filesDir, "config"), if (virtual && packageName != null) "cpuinfo_$packageName" else "cpuinfo").takeIf(File::isFile)?.readText().orEmpty()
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

private fun screenFieldLabel(key: String): String = when (key) {
    "SCREEN_RESOLUTION" -> "Resolution"
    "SCREEN_FPS" -> "FPS"
    else -> "Dots Per Inch (DPI)"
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
            )
        }
        .distinctBy { it.packageName }
        .sortedBy { it.label.lowercase() }
}

@Composable
private fun appIcon(app: InstalledApp, size: Dp = 40.dp) {
    val icon = remember(app.packageName) { app.icon.toBitmap(96, 96).asImageBitmap() }
    Image(bitmap = icon, contentDescription = app.label, modifier = Modifier.size(size))
}

private fun openUrl(context: Context, id: Int) {
    runCatching { context.startActivity(Intent(Intent.ACTION_VIEW, Uri.parse(context.getString(id)))) }
}

private fun importLsfgDll(context: Context, uri: Uri, packageName: String): String {
    val directory = requireNotNull(context.getExternalFilesDir("lsfg/$packageName")) { "External app storage is unavailable" }
    check(directory.exists() || directory.mkdirs()) { "Could not create LSFG storage directory" }
    val temporaryFile = File(directory, "lossless.dll.uploading")
    val destination = File(directory, "lossless.dll")
    try {
        val input = requireNotNull(context.contentResolver.openInputStream(uri)) { "Could not open selected file" }
        input.use { source ->
            temporaryFile.outputStream().buffered().use { output ->
                val first = source.read()
                val second = source.read()
                require(first == 0x4D && second == 0x5A) { "Selected file is not a Windows DLL" }
                output.write(first)
                output.write(second)
                var totalBytes = 2L
                val buffer = ByteArray(8192)
                while (true) {
                    val count = source.read(buffer)
                    if (count < 0) break
                    totalBytes += count
                    require(totalBytes <= MAX_LSFG_DLL_BYTES) { "DLL exceeds 32 MiB" }
                    output.write(buffer, 0, count)
                }
                require(totalBytes >= 128) { "DLL is too small" }
            }
        }
        Os.rename(temporaryFile.absolutePath, destination.absolutePath)
        return destination.absolutePath
    } finally {
        temporaryFile.delete()
    }
}
