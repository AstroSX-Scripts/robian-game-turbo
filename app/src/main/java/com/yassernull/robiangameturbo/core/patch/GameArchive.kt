// A game as it was picked: one APK, or an .apks, .apkm or .xapk file with several. The same as tools/apk_patch/bundle.py
package com.yassernull.robiangameturbo.core.patch

import com.yassernull.robiangameturbo.R
import java.io.File
import java.io.OutputStream
import java.util.zip.ZipEntry
import java.util.zip.ZipException
import java.util.zip.ZipFile
import java.util.zip.ZipOutputStream

private const val MANIFEST = "AndroidManifest.xml"

/** One APK of a game, and the files it gets. */
internal class GamePart(var file: File, val names: List<String>, val raw: ByteArray) {
    val manifest = BinaryManifest(raw)
    val files = linkedMapOf<String, Payload>()

    /** Empty for the base. */
    val split: String = manifest.first("manifest")?.let { manifest.textOf(it, "split") }.orEmpty()

    val minSdk: Int get() = manifest.first("manifest/uses-sdk")?.let { manifest.value(it, "minSdkVersion") as? Int } ?: 1

    companion object {
        fun read(file: File): GamePart = openZip(file) { apk ->
            val manifest = apk.getEntry(MANIFEST) ?: throw PatchException(R.string.patch_error_not_apk)
            GamePart(file, apk.entries().asSequence().map(ZipEntry::getName).toList(), apk.getInputStream(manifest).use { it.readBytes() })
        }
    }
}

internal fun <T> openZip(file: File, use: (ZipFile) -> T): T {
    val zip = try {
        ZipFile(file)
    } catch (_: ZipException) {
        throw PatchException(R.string.patch_error_not_apk)
    }
    return zip.use(use)
}

internal object GameArchive {
    /** The names of the APKs in [file]; none when it is an APK itself. */
    fun apks(file: File): List<String> = openZip(file) { zip ->
        if (zip.getEntry(MANIFEST) != null) return@openZip emptyList()
        val names = zip.entries().asSequence().map(ZipEntry::getName).filter { it.endsWith(".apk", ignoreCase = true) }.toList()
        names.ifEmpty { throw PatchException(R.string.patch_error_not_apk) }
    }

    /** Copies the APKs out, under names of our own: those in the archive are not trusted as paths. */
    fun extract(archive: File, names: List<String>, folder: File, alive: () -> Unit): Map<String, File> = openZip(archive) { zip ->
        names.withIndex().associate { (number, name) ->
            val target = File(folder, "$number.apk")
            zip.getInputStream(zip.getEntry(name)).use { input -> target.outputStream().use { input.copyWhile(it, alive) } }
            name to target
        }
    }

    /** Writes [archive] with the files of [changed] in the place of their namesakes. */
    fun replace(archive: File, out: OutputStream, changed: Map<String, File>, alive: () -> Unit) = openZip(archive) { old ->
        val new = ZipOutputStream(out)
        old.comment?.let(new::setComment)
        for (entry in old.entries()) {
            val file = changed[entry.name]
            val copy = ZipEntry(entry.name)
            copy.time = entry.time
            copy.method = if (entry.method == ZipEntry.STORED) ZipEntry.STORED else ZipEntry.DEFLATED
            val payload = file?.let(Payload::of) ?: Payload(entry.size, entry.crc) { old.getInputStream(entry) }
            if (copy.method == ZipEntry.STORED) {
                copy.size = payload.size
                copy.compressedSize = payload.size
                copy.crc = payload.crc
            }
            new.putNextEntry(copy)
            if (!entry.isDirectory) payload.open().use { it.copyWhile(new, alive) }
            new.closeEntry()
        }
        new.finish()
        out.flush()
    }
}
