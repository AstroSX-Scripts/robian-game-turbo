// A game's settings file, with changes held back until they are written
package com.yassernull.robiangameturbo.services.overlay

import java.io.File
import java.util.Properties

/** Settings in [file]. Changes wait in memory until [write], as a slider sends many values while it is dragged. */
internal class PendingConfig(private val file: () -> File?) {
    private val pending = LinkedHashMap<String, String?>()

    private fun read(): Properties = Properties().also { p ->
        runCatching { file()?.takeIf(File::isFile)?.inputStream()?.use(p::load) }
    }

    /** The saved settings with the changes not yet written; null removes a key. */
    fun values(): Map<String, String> {
        val config = read()
        return config.stringPropertyNames().associateWith { config.getProperty(it) } applying pending
    }

    fun change(changes: Map<String, String?>) {
        pending.putAll(changes)
    }

    /** Writes the waiting changes and returns their keys. */
    fun write(): Set<String> {
        if (pending.isEmpty()) return emptySet()
        val changes = LinkedHashMap(pending)
        pending.clear()
        val file = file() ?: return emptySet()
        file.parentFile?.mkdirs()
        val p = read()
        changes.forEach { (key, value) -> if (value == null) p.remove(key) else p.setProperty(key, value) }
        val tmp = File(file.parentFile, file.name + ".tmp")
        tmp.outputStream().use { p.store(it, null) }
        if (!tmp.renameTo(file)) {
            file.outputStream().use { p.store(it, null) }
            tmp.delete()
        }
        return changes.keys
    }
}

internal infix fun Map<String, String>.applying(changes: Map<String, String?>): Map<String, String> {
    if (changes.isEmpty()) return this
    val result = toMutableMap()
    changes.forEach { (key, value) -> if (value == null) result.remove(key) else result[key] = value }
    return result
}
