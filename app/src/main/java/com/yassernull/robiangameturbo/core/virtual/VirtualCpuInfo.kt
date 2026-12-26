package com.yassernull.robiangameturbo.core.virtual

import android.util.Log
import java.io.File

internal object VirtualCpuInfo {
    private val fields = setOf("processor", "CPU implementer", "CPU architecture", "CPU variant", "CPU part", "CPU revision")

    fun prepare(source: File): File? = runCatching {
        val normalized = normalize(source.readText())
        val target = File(source.parentFile, "${source.name}.normalized")
        if (!target.isFile || target.readText() != normalized) target.writeText(normalized)
        target
    }.onFailure { Log.w("VirtualCpuInfo", "Using system cpuinfo: ${it.message}") }.getOrNull()

    /** Kernel layout ("key\t: value"); throws when the processor records are unusable. */
    fun normalize(text: String): String {
        val processors = mutableListOf<MutableMap<String, String>>()
        val normalized = text.lines().dropLastWhile(String::isEmpty).joinToString("\n") { line ->
            val colon = line.indexOf(':')
            if (colon < 0) {
                line
            } else {
                val key = line.substring(0, colon).trim()
                val value = line.substring(colon + 1).trim()
                if (key == "processor") processors.add(mutableMapOf())
                processors.lastOrNull()?.put(key, value)
                // Match the kernel layout; some readers match the tab literally.
                if (key == "CPU architecture") "$key: $value" else "$key\t: $value"
            }
        } + "\n"
        check(processors.isNotEmpty()) { "No processor records" }
        check(
            processors.all { record ->
                fields.all { key -> record[key]?.let { runCatching { java.lang.Long.decode(it) >= 0 }.getOrDefault(false) } == true }
            },
        ) { "Incomplete processor records" }
        check(processors.map { it.getValue("processor") }.distinct().size == processors.size) { "Duplicate processors" }
        return normalized
    }
}
