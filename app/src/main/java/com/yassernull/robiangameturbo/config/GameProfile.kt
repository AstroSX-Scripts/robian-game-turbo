// A game's saved settings, shared by the app's settings screen and the in-game menu
package com.yassernull.robiangameturbo.config

import android.content.Context
import com.yassernull.robiangameturbo.virtual.VirtualCpuInfo
import java.io.File
import java.util.Properties

internal fun appConfigFile(context: Context, packageName: String): File = File(File(context.filesDir, "config"), packageName)

internal fun readAppConfig(context: Context, packageName: String): Properties = Properties().apply {
    appConfigFile(context, packageName).takeIf(File::exists)?.inputStream()?.use(::load)
}

internal fun readDeviceModuleProps(context: Context, packageName: String): Map<String, String> = readAppConfig(context, packageName).stringPropertyNames().asSequence()
    .filter { it.startsWith("prop>") && it != "prop>ro.soc.model" && it != "prop>ro.soc.manufacturer" }
    .associate { key -> key.removePrefix("prop>") to readAppConfig(context, packageName).getProperty(key) }

internal fun writeDeviceModuleConfig(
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

internal fun writeCpuModelConfig(context: Context, packageName: String, enabled: Boolean, socModel: String?, socManufacturer: String?, cpuInfo: String) {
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

// The module serves this text as /proc/cpuinfo as is, so store the kernel layout
// the virtual environment would produce; keep the text when it cannot be parsed.
internal fun normalizedCpuInfo(text: String): String = runCatching { VirtualCpuInfo.normalize(text) }.getOrDefault(text)

internal fun readCpuInfo(context: Context, packageName: String? = null): String = runCatching {
    val config = File(context.filesDir, "config")
    (packageName?.let { File(config, "cpuinfo_$it") }?.takeIf(File::isFile) ?: File(config, "cpuinfo").takeIf(File::isFile))?.readText().orEmpty()
}.getOrDefault("")

// The virtual environment and the module's companion read cpuinfo_<package>
// whenever the profile sets prop>ro.soc.model. Recreate it when it is missing:
// from the bundled model with that SoC, or from the shared file older versions
// wrote in non-virtual mode.
internal fun ensureCpuInfoFile(context: Context, packageName: String, models: List<CpuModel>) {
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

internal fun writeAppConfig(context: Context, packageName: String, enabled: Boolean, updates: Map<String, String>) {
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
