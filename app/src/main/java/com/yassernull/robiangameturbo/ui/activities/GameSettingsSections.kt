// The sections of a game's settings, each in its own composable
package com.yassernull.robiangameturbo.ui.activities

import androidx.compose.animation.AnimatedVisibility
import androidx.compose.animation.expandVertically
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.animation.shrinkVertically
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Memory
import androidx.compose.material.icons.filled.Refresh
import androidx.compose.material3.Button
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Switch
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.unit.dp
import com.yassernull.robiangameturbo.R
import com.yassernull.robiangameturbo.config.CpuModel
import com.yassernull.robiangameturbo.config.CpuTuningOptions
import com.yassernull.robiangameturbo.config.DeviceModule
import com.yassernull.robiangameturbo.config.GpuConfigOptions
import com.yassernull.robiangameturbo.config.ScreenOptions
import com.yassernull.robiangameturbo.config.selectedDeviceModule
import com.yassernull.robiangameturbo.graphics.Upscaler
import com.yassernull.robiangameturbo.system.CpuTuning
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

@Composable
internal fun deviceSettings(
    values: Map<String, String>,
    modules: List<DeviceModule>,
    onCustomClick: () -> Unit,
    onModuleChange: (Map<String, String>) -> Unit,
) {
    configDropdownRow(
        label = stringResource(R.string.device_module),
        value = selectedDeviceModule(values, modules),
        options = listOf("Default", "Custom") + modules.map { it.name },
        dividerAfterFirst = true,
        onCustomOptionClick = onCustomClick,
        onSelect = { moduleName ->
            if (moduleName == "Default") {
                onModuleChange(emptyMap())
            } else {
                modules.firstOrNull { it.name == moduleName }?.let { onModuleChange(it.props) }
            }
        },
    )
}

/** [onModelChange] gets null for Default. [onCustomClick] gets the stored SoC model and the bundled model that has it, if any. */
@Composable
internal fun cpuSettings(
    values: Map<String, String>,
    models: List<CpuModel>,
    tuning: CpuTuningOptions,
    rooted: Boolean,
    onCustomClick: (storedSocModel: String, knownModel: CpuModel?) -> Unit,
    onModelChange: (CpuModel?) -> Unit,
    onSettingChange: (String, String) -> Unit,
) {
    val storedSocModel = values["prop>ro.soc.model"].orEmpty()
    val selectedCpuModel = when {
        storedSocModel.isBlank() -> "Default"
        models.any { it.socModel == storedSocModel } -> models.first { it.socModel == storedSocModel }.name
        else -> "Custom"
    }
    configDropdownRow(
        label = stringResource(R.string.cpu_model),
        value = selectedCpuModel,
        options = listOf("Default", "Custom") + models.map { it.name },
        dividerAfterFirst = true,
        onCustomOptionClick = { onCustomClick(storedSocModel, models.firstOrNull { it.socModel == storedSocModel }) },
        onSelect = { modelName ->
            if (modelName == "Default") {
                onModelChange(null)
            } else {
                models.firstOrNull { it.name == modelName }?.let { onModelChange(it) }
            }
        },
    )
    switchRow(
        title = stringResource(R.string.menu_performance_mode),
        checked = values[CpuTuning.PERFORMANCE_KEY].toBoolean() && rooted,
        enabled = rooted,
        icon = Icons.Default.Memory,
    ) { onSettingChange(CpuTuning.PERFORMANCE_KEY, it.toString()) }
    for ((label, key, choices) in listOf(
        Triple(R.string.cpu_governor, CpuTuning.GOVERNOR_KEY, tuning.governors),
        Triple(R.string.cpu_min_frequency, CpuTuning.MIN_KEY, tuning.frequencies),
        Triple(R.string.cpu_max_frequency, CpuTuning.MAX_KEY, tuning.frequencies),
    )) {
        configDropdownRow(
            label = stringResource(label),
            value = values[key].orEmpty().ifBlank { "Default" },
            options = listOf("Default") + choices,
            enabled = rooted,
            dividerAfterFirst = true,
            onSelect = { onSettingChange(key, it) },
        )
    }
}

@Composable
internal fun gpuSettings(
    values: Map<String, String>,
    options: GpuConfigOptions,
    gpuName: String,
    advanced: Boolean,
    onAdvancedChange: (Boolean) -> Unit,
    onCustomNameClick: () -> Unit,
    onNameChange: (String) -> Unit,
    onCustomVendorClick: () -> Unit,
    onSettingChange: (String, String) -> Unit,
) {
    configDropdownRow(
        label = stringResource(R.string.gpu_name),
        value = gpuName,
        options = listOf("Default", "Custom") + options.gpuNames,
        onCustomOptionClick = onCustomNameClick,
        dividerAfterFirst = true,
        onSelect = onNameChange,
    )
    configDropdownRow(
        label = stringResource(R.string.gpu_vendor),
        value = values["GPU_VENDOR"].orEmpty(),
        options = options.gpuVendors,
        dividerAfterFirst = true,
        selectedDisplay = values["GPU_VENDOR_CUSTOM"].orEmpty(),
        onCustomOptionClick = onCustomVendorClick,
        onSelect = { onSettingChange("GPU_VENDOR", it) },
    )
    Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
        Text(stringResource(R.string.gpu_advanced), style = MaterialTheme.typography.titleMedium, modifier = Modifier.weight(1f))
        Switch(checked = advanced, onCheckedChange = onAdvancedChange)
    }
    AnimatedVisibility(
        visible = advanced,
        enter = expandVertically() + fadeIn(),
        exit = shrinkVertically() + fadeOut(),
    ) {
        Column {
            configDropdownRow(stringResource(R.string.gpu_type), values["GPU_TYPE"].orEmpty(), options.gpuTypes, dividerAfterFirst = true) { onSettingChange("GPU_TYPE", it) }
            configTextRow(stringResource(R.string.gpu_vendor_id), values["VENDOR_ID"].orEmpty(), "") { onSettingChange("VENDOR_ID", it) }
            configTextRow(stringResource(R.string.gpu_device_id), values["DEVICE_ID"].orEmpty(), "") { onSettingChange("DEVICE_ID", it) }
            configDropdownRow(stringResource(R.string.gpu_opengl_es_version), values["OPENGL_ES_VERSION"].orEmpty(), options.openGlEsVersions, dividerAfterFirst = true) { onSettingChange("OPENGL_ES_VERSION", it) }
            configDropdownRow(stringResource(R.string.gpu_vulkan_version), values["VULKAN_VERSION"].orEmpty(), options.vulkanVersions, dividerAfterFirst = true) { onSettingChange("VULKAN_VERSION", it) }
            configDropdownRow(stringResource(R.string.gpu_glsl_version), values["GLSL_VERSION"].orEmpty(), options.glslVersions, dividerAfterFirst = true) { onSettingChange("GLSL_VERSION", it) }
            configDropdownRow(stringResource(R.string.gpu_egl_version), values["EGL_VERSION"].orEmpty(), options.eglVersions, dividerAfterFirst = true) { onSettingChange("EGL_VERSION", it) }
            configTextRow(stringResource(R.string.gpu_driver_version), values["DRIVER_VERSION"].orEmpty(), "") { onSettingChange("DRIVER_VERSION", it) }
            configTextRow(stringResource(R.string.gpu_driver_name), values["DRIVER_NAME"].orEmpty(), "") { onSettingChange("DRIVER_NAME", it) }
            configTextRow(stringResource(R.string.gpu_driver_info), values["DRIVER_INFO"].orEmpty(), "") { onSettingChange("DRIVER_INFO", it) }
        }
    }
}

@Composable
internal fun framesSettings(values: Map<String, String>, enabled: Boolean, onSettingChange: (String, String) -> Unit) {
    frameGenerationSettings(
        values = values,
        enabled = enabled,
        onSettingChange = onSettingChange,
    )
    gameFpsSlider(
        storedValue = values["GAME_FPS"].orEmpty(),
        enabled = enabled,
        unlockValue = values["VIRTUAL_UNLOCK_FPS"].orEmpty(),
        onUnlockValueChange = { onSettingChange("VIRTUAL_UNLOCK_FPS", it) },
    ) { onSettingChange("GAME_FPS", it) }
    lowLatencySwitch(
        values = values,
        enabled = enabled,
        onSettingChange = onSettingChange,
    )
    frameBlendingSettings(
        values = values,
        enabled = enabled,
        onSettingChange = onSettingChange,
    )
}

@Composable
internal fun graphicsSettings(values: Map<String, String>, screen: ScreenOptions, enabled: Boolean, onSettingChange: (String, String) -> Unit) {
    upscalerSettings(
        storedValue = values[Upscaler.KEY].orEmpty(),
        resolutionReduced = resolutionReduced(values["SCREEN_RESOLUTION"].orEmpty(), screen.nativeWidth, screen.nativeHeight),
        enabled = enabled,
    ) { onSettingChange(Upscaler.KEY, it) }
    textureQualitySettings(
        values = values,
        enabled = enabled,
        onSettingChange = onSettingChange,
    )
    motionBlurSettings(
        values = values,
        enabled = enabled,
        showRestartHint = true,
        onSettingChange = onSettingChange,
    )
}

/** [onCustomField] gets the setting to type in and the text it starts with. */
@Composable
internal fun screenSettings(
    values: Map<String, String>,
    screen: ScreenOptions,
    enabled: Boolean,
    onCustomField: (field: String, draft: String) -> Unit,
    onSettingChange: (String, String) -> Unit,
) {
    resolutionSlider(
        storedValue = values["SCREEN_RESOLUTION"].orEmpty(),
        nativeWidth = screen.nativeWidth,
        nativeHeight = screen.nativeHeight,
        onCustomClick = {
            onCustomField("SCREEN_RESOLUTION", values["SCREEN_RESOLUTION"].orEmpty().takeUnless { it == "Default" || it == "Custom" } ?: values["SCREEN_RESOLUTION_CUSTOM"].orEmpty())
        },
    ) { onSettingChange("SCREEN_RESOLUTION", it) }
    screenFpsSlider(
        storedValue = values["SCREEN_FPS"].orEmpty(),
    ) { onSettingChange("SCREEN_FPS", it) }
    dpiSlider(
        storedValue = values["SCREEN_DPI"].orEmpty(),
        onCustomClick = { onCustomField("SCREEN_DPI", values["SCREEN_DPI"].orEmpty().takeUnless { it == "Default" }.orEmpty()) },
    ) { onSettingChange("SCREEN_DPI", it) }
    Text(stringResource(R.string.menu_counters), style = MaterialTheme.typography.titleMedium, color = MaterialTheme.colorScheme.primary, modifier = Modifier.padding(top = 8.dp))
    overlayCounterSettings(values, enabled = enabled) { changes -> changes.forEach { (key, value) -> onSettingChange(key, value) } }
}

@Composable
internal fun touchSettings(values: Map<String, String>, enabled: Boolean, onSettingChange: (String, String) -> Unit) {
    touchSensitivitySettings(
        values = values,
        enabled = enabled,
        onSettingChange = onSettingChange,
    )
}

/** Starting the game in the virtual space, and its session log. */
@Composable
internal fun virtualLaunchSettings(
    canLaunch: Boolean,
    starting: Boolean,
    error: String?,
    onLaunch: () -> Unit,
    onSessionLog: () -> Unit,
) {
    Button(
        enabled = canLaunch && !starting,
        onClick = onLaunch,
        modifier = Modifier.fillMaxWidth(),
    ) {
        Text(stringResource(if (starting) R.string.virtual_app_starting else R.string.virtual_app_launch))
    }
    TextButton(onClick = onSessionLog) { Text(stringResource(R.string.virtual_session_log)) }
    error?.let {
        Text(stringResource(R.string.virtual_app_error, it), color = MaterialTheme.colorScheme.error)
    }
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
