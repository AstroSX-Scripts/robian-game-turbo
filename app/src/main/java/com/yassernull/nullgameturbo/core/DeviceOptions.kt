// What the device settings can be set to: bundled models and what this phone offers
package com.yassernull.nullgameturbo.core

import android.content.Context
import android.graphics.Point
import android.view.Display
import android.view.WindowManager
import org.json.JSONObject
import java.io.File
import java.util.Locale

internal fun selectedDeviceModule(values: Map<String, String>, modules: List<DeviceModule>): String {
    val props = values.filterKeys { it.startsWith("prop>") && it != "prop>ro.soc.model" && it != "prop>ro.soc.manufacturer" }.mapKeys { it.key.removePrefix("prop>") }
    if (props.isEmpty()) return "Default"
    return modules.firstOrNull { it.props == props }?.name ?: "Custom"
}

internal data class GpuConfigOptions(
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

internal data class DeviceModule(val name: String, val props: Map<String, String>)

internal data class CpuModel(val name: String, val socModel: String, val socManufacturer: String, val cpuInfo: String)

internal fun loadGpuConfigOptions(context: Context): GpuConfigOptions = runCatching {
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

internal data class CpuTuningOptions(val governors: List<String>, val frequencies: List<String>)

internal fun loadCpuTuningOptions(): CpuTuningOptions {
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

internal fun formatCpuFrequency(kilohertz: Long): String {
    val ghz = String.format(Locale.US, "%.2f", kilohertz / 1_000_000.0).trimEnd('0').trimEnd('.')
    return "$ghz GHz"
}

internal data class ScreenOptions(
    /** Largest display mode in the current orientation; 0 when unknown. */
    val nativeWidth: Int = 0,
    val nativeHeight: Int = 0,
)

@Suppress("DEPRECATION")
internal fun loadScreenOptions(context: Context): ScreenOptions = runCatching {
    val display = if (android.os.Build.VERSION.SDK_INT >= 30) {
        context.display
    } else {
        (context.getSystemService(Context.WINDOW_SERVICE) as WindowManager).defaultDisplay
    } ?: return@runCatching ScreenOptions()
    val realSize = Point()
    display.getRealSize(realSize)
    val portrait = realSize.y >= realSize.x
    fun dimensions(mode: Display.Mode): Pair<Int, Int> {
        val shortSide = minOf(mode.physicalWidth, mode.physicalHeight)
        val longSide = maxOf(mode.physicalWidth, mode.physicalHeight)
        return if (portrait) shortSide to longSide else longSide to shortSide
    }
    val largest = display.supportedModes.maxByOrNull { it.physicalWidth.toLong() * it.physicalHeight }
        ?: return@runCatching ScreenOptions()
    val (originalWidth, originalHeight) = dimensions(largest)
    ScreenOptions(originalWidth, originalHeight)
}.getOrDefault(ScreenOptions())
