// What a finished guest process left behind: why it exited, which game it ran, and its native crash report
package com.yassernull.robiangameturbo.core.virtual

import android.app.ApplicationExitInfo
import android.content.Context
import java.io.File
import java.util.Properties

internal fun isAbnormal(exit: ApplicationExitInfo): Boolean = when (exit.reason) {
    ApplicationExitInfo.REASON_CRASH,
    ApplicationExitInfo.REASON_CRASH_NATIVE,
    ApplicationExitInfo.REASON_ANR,
    ApplicationExitInfo.REASON_LOW_MEMORY,
    ApplicationExitInfo.REASON_EXCESSIVE_RESOURCE_USAGE,
    ApplicationExitInfo.REASON_DEPENDENCY_DIED,
    -> true
    ApplicationExitInfo.REASON_SIGNALED ->
        exit.status != 9 || !exit.description.orEmpty().startsWith("exit_self_")
    else -> false
}

internal data class GuestIdentity(val guest: String, val process: String, val boundAt: Long)

internal fun sessionDirectory(context: Context, startedAt: Long): File = File(context.filesDir, "virtual-diagnostics/$startedAt")

internal fun sessionIdentities(context: Context, startedAt: Long): Map<Int, GuestIdentity> = sessionDirectory(context, startedAt).listFiles { f -> f.name.endsWith(".identity") }
    .orEmpty().mapNotNull { file ->
        runCatching {
            val pid = file.name.substringBefore('.').toInt()
            val props = Properties().apply { file.inputStream().use { load(it) } }
            val guest = requireNotNull(props.getProperty("package"))
            val process = requireNotNull(props.getProperty("process"))
            val bound = requireNotNull(props.getProperty("bound_at")).toLong()
            require(bound >= startedAt)
            pid to GuestIdentity(guest, process, bound)
        }.getOrNull()
    }.toMap()

internal fun nativeEventSummary(context: Context, startedAt: Long, pid: Int): String? {
    val file = File(sessionDirectory(context, startedAt), "$pid.native")
    if (!file.isFile || file.length() !in 1L..(2L * 1024 * 1024)) return null
    val event = runCatching {
        val events = file.readText().split("--- NATIVE EVENT ---").drop(1)
        events.lastOrNull { it.trimStart().startsWith("abort\n") } ?: events.lastOrNull()
    }.getOrNull()?.takeIf(String::isNotBlank) ?: return null
    val framePattern = Regex("(?m)^(?:frame|origin frame): 0x([0-9a-fA-F]+)$")
    val prefix = event.substringBefore("maps:")
    val header = prefix.lineSequence()
        .filterNot { framePattern.matches(it.trim()) }
        .joinToString("\n")
        .trim()
    val pc = Regex("(?m)^pc: 0x([0-9a-fA-F]+)$").find(header)
        ?.groupValues?.getOrNull(1)?.toULongOrNull(16)
    data class Mapping(val start: ULong, val end: ULong, val fileOffset: ULong, val path: String)
    val mapPattern = Regex("^([0-9a-fA-F]+)-([0-9a-fA-F]+)\\s+\\S+\\s+([0-9a-fA-F]+)\\s+\\S+\\s+\\S+\\s*(.*)$")
    val mappings = event.substringAfter("maps:", "").substringBefore("--- END NATIVE EVENT ---")
        .lineSequence()
        .mapNotNull { line ->
            val match = mapPattern.matchEntire(line.trim()) ?: return@mapNotNull null
            val start = match.groupValues[1].toULongOrNull(16) ?: return@mapNotNull null
            val end = match.groupValues[2].toULongOrNull(16) ?: return@mapNotNull null
            val offset = match.groupValues[3].toULongOrNull(16) ?: return@mapNotNull null
            Mapping(start, end, offset, match.groupValues[4].ifBlank { "[anonymous mapping]" })
        }
        .toList()
    fun describe(address: ULong): String {
        val mapping = mappings.firstOrNull { address >= it.start && address < it.end }
            ?: return "0x${address.toString(16)} (no mapping found)"
        val imageOffset = address - mapping.start + mapping.fileOffset
        return "0x${address.toString(16)} ${mapping.path} +0x${imageOffset.toString(16)}"
    }
    val crashFrames = framePattern.findAll(prefix)
        .filter { it.value.startsWith("frame:") }
        .mapNotNull { it.groupValues[1].toULongOrNull(16) }
        .toList()
    val originFrames = framePattern.findAll(prefix)
        .filter { it.value.startsWith("origin frame:") }
        .mapNotNull { it.groupValues[1].toULongOrNull(16) }
        .toList()
    val abortBacktrace = framePattern.findAll(event.substringAfter("--- END NATIVE EVENT ---", ""))
        .mapNotNull { it.groupValues[1].toULongOrNull(16) }
        .toList()
    return buildString {
        append(header)
        if (pc != null) append("\nPC image: ").append(describe(pc))
        if (crashFrames.isNotEmpty()) {
            append("\nCrash-thread stack (best effort):\n")
            append(crashFrames.take(24).mapIndexed { index, address -> "#$index ${describe(address)}" }.joinToString("\n"))
        }
        if (originFrames.isNotEmpty()) {
            append("\nSignal-sender stack:\n")
            append(originFrames.take(24).mapIndexed { index, address -> "#$index ${describe(address)}" }.joinToString("\n"))
        }
        if (abortBacktrace.isNotEmpty()) {
            append("\nAbort-call stack:\n")
            append(abortBacktrace.take(24).mapIndexed { index, address -> "#$index ${describe(address)}" }.joinToString("\n"))
        }
    }
}

internal fun reasonName(reason: Int): String = when (reason) {
    ApplicationExitInfo.REASON_CRASH -> "Java crash"
    ApplicationExitInfo.REASON_CRASH_NATIVE -> "Native crash"
    ApplicationExitInfo.REASON_ANR -> "App not responding"
    ApplicationExitInfo.REASON_LOW_MEMORY -> "Killed for low memory"
    ApplicationExitInfo.REASON_EXCESSIVE_RESOURCE_USAGE -> "Excessive resource use"
    ApplicationExitInfo.REASON_SIGNALED -> "Killed by signal"
    ApplicationExitInfo.REASON_DEPENDENCY_DIED -> "Dependency died"
    ApplicationExitInfo.REASON_EXIT_SELF -> "Exited itself"
    ApplicationExitInfo.REASON_USER_REQUESTED -> "User requested stop"
    else -> "Other process exit"
}

internal fun signalName(status: Int): String? = when (status) {
    6 -> "SIGABRT"
    7 -> "SIGBUS"
    9 -> "SIGKILL"
    11 -> "SIGSEGV"
    4 -> "SIGILL"
    8 -> "SIGFPE"
    else -> null
}

internal fun belongsToProcess(line: String, pid: String?): Boolean {
    if (pid == null) return false
    // logcat -v threadtime: date, time, PID, TID, priority, tag, message.
    return line.trimStart().split(Regex("\\s+"), limit = 4).getOrNull(2) == pid
}
