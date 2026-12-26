// Packs the app's own in-game menu, taken from the app's APK, for a game. The same as tools/apk_patch/menu.py
package com.yassernull.robiangameturbo.core.patch

import java.io.File
import java.io.OutputStream
import java.security.DigestOutputStream
import java.security.MessageDigest
import java.util.zip.GZIPOutputStream
import java.util.zip.ZipEntry
import java.util.zip.ZipFile

internal object MenuPack {
    // What the menu needs. The app's engine and the virtual environment's files stay out.
    private val WANTED = Regex(
        "AndroidManifest\\.xml|resources\\.arsc|classes\\d*\\.dex|res/.+|assets/config\\.json|META-INF/services/.+|" +
            "lib/(?:arm64-v8a|armeabi-v7a)/libandroidx\\.graphics\\.path\\.so",
    )

    /** Writes the menu of [app] to [target], compressed as a whole; its version. */
    fun pack(app: File, target: File, alive: () -> Unit): String {
        val digest = MessageDigest.getInstance("SHA-256")
        ZipFile(app).use { apk ->
            val entries = apk.entries().asSequence().filter { WANTED.matches(it.name) }.sortedBy(ZipEntry::getName).toList()
            check(entries.any { it.name == "resources.arsc" }) { "${app.name} has no resources" }
            GZIPOutputStream(DigestOutputStream(target.outputStream().buffered(), digest) as OutputStream, 1 shl 16).use { out ->
                val zip = PlainZip(out)
                entries.forEach { entry -> zip.add(entry.name, Payload(entry.size, entry.crc) { apk.getInputStream(entry) }, alive) }
                zip.finish()
            }
        }
        return digest.digest().toHex().take(16)
    }
}

internal fun ByteArray.toHex() = joinToString("") { "%02x".format(it) }
