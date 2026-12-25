// Adds files to an APK without moving any byte of the old ones. The same as tools/apk_patch/apkzip.py
package com.yassernull.robiangameturbo.patch

import com.yassernull.robiangameturbo.R
import java.io.ByteArrayInputStream
import java.io.File
import java.io.InputStream
import java.io.OutputStream
import java.io.RandomAccessFile
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.util.zip.CRC32

private const val LOCAL = 0x04034B50
private const val CENTRAL = 0x02014B50
private const val DIRECTORY_END = 0x06054B50
private const val DIRECTORY_END_SIZE = 22
private const val DATE = 0x0021 // 1980-01-01, the first a ZIP can hold
private const val PAGE = 16384
private const val BLOCK = 1 shl 20
private const val MOST_BYTES = 0xFFFFFFFFL
private const val MOST_ENTRIES = 0xFFFF
private val SIGNING_BLOCK = "APK Sig Block 42".toByteArray()
private val SIGNATURE = Regex("META-INF/(MANIFEST\\.MF|SIG-[^/]*|[^/]*\\.(SF|RSA|DSA|EC))", RegexOption.IGNORE_CASE)

private fun little(size: Int) = ByteBuffer.allocate(size).order(ByteOrder.LITTLE_ENDIAN)
private fun ByteBuffer.short(value: Int) = putShort(value.toShort())
private fun ByteBuffer.int(value: Long) = putInt(value.toInt())
private fun ByteBuffer.u16(at: Int) = getShort(at).toInt() and 0xFFFF
private fun ByteBuffer.u32(at: Int) = getInt(at).toLong() and MOST_BYTES

/** Copies all of [this]; [alive] is asked between blocks and throws to stop. */
internal fun InputStream.copyWhile(out: OutputStream, alive: () -> Unit, copied: (Long) -> Unit = {}): Long {
    val block = ByteArray(BLOCK)
    var total = 0L
    while (true) {
        alive()
        val size = read(block)
        if (size < 0) return total
        out.write(block, 0, size)
        total += size
        copied(total)
    }
}

/** A file to put into an archive. */
internal class Payload(val size: Long, val crc: Long, val open: () -> InputStream) {
    companion object {
        fun of(bytes: ByteArray) = Payload(bytes.size.toLong(), CRC32().apply { update(bytes) }.value) { ByteArrayInputStream(bytes) }

        fun of(file: File): Payload {
            val crc = CRC32()
            file.inputStream().use { input ->
                val block = ByteArray(BLOCK)
                while (true) {
                    val size = input.read(block)
                    if (size < 0) break
                    crc.update(block, 0, size)
                }
            }
            return Payload(file.length(), crc.value) { file.inputStream() }
        }
    }
}

/** Writes an archive of files that are not compressed, so that Android maps them where they are. */
internal class PlainZip(private val out: OutputStream, private var position: Long = 0) {
    private val records = mutableListOf<ByteArray>()

    fun keep(record: ByteArray) {
        records += record
    }

    fun add(name: String, payload: Payload, alive: () -> Unit) {
        val encoded = name.toByteArray(Charsets.UTF_8)
        val offset = position
        // Archives over 4 GB are refused at the end; the numbers here only have to survive until then.
        val alignment = if (name.endsWith(".so")) PAGE else 4
        var padding = Math.floorMod(-(offset + 30 + encoded.size), alignment.toLong()).toInt()
        if (padding in 1..3) padding += alignment
        val flags = if (encoded.size == name.length) 0 else 0x800
        val header = little(30 + encoded.size + padding).putInt(LOCAL).short(20).short(flags).short(0).short(0).short(DATE)
        header.int(payload.crc).int(payload.size).int(payload.size).short(encoded.size).short(padding).put(encoded)
        // The extra field zipalign and apksigner use for padding.
        if (padding > 0) header.short(0xD935).short(padding - 4)
        out.write(header.array())
        val written = payload.open().use { it.copyWhile(out, alive) }
        check(written == payload.size) { "$name changed while it was read" }
        position += header.capacity() + written
        val record = little(46 + encoded.size).putInt(CENTRAL).short(0x0314).short(20).short(flags).short(0).short(0).short(DATE)
        record.int(payload.crc).int(payload.size).int(payload.size).short(encoded.size).short(0).short(0).short(0).short(0)
        record.putInt("100644".toInt(8) shl 16).int(offset).put(encoded)
        records += record.array()
    }

    fun finish(comment: ByteArray = ByteArray(0)) {
        val size = records.sumOf { it.size.toLong() }
        if (records.size >= MOST_ENTRIES || position + size >= MOST_BYTES) throw PatchException(R.string.patch_error_too_large)
        records.forEach(out::write)
        val end = little(DIRECTORY_END_SIZE).putInt(DIRECTORY_END).short(0).short(0).short(records.size).short(records.size)
        out.write(end.int(size).int(position).short(comment.size).array())
        out.write(comment)
    }
}

/** The list of files at the end of an archive. */
internal class ZipDirectory(file: File) {
    /** [bytes] is the whole record, as it is stored. */
    class Record(val name: String, val bytes: ByteArray)

    val records: List<Record>
    val comment: ByteArray

    /** Where the files end: before the signing block, if there is one. */
    val contentEnd: Long

    init {
        RandomAccessFile(file, "r").use { raw ->
            val tail = ByteArray(minOf(raw.length(), DIRECTORY_END_SIZE + 0xFFFFL).toInt())
            raw.seek(raw.length() - tail.size)
            raw.readFully(tail)
            val end = ByteBuffer.wrap(tail).order(ByteOrder.LITTLE_ENDIAN)
            val at = (tail.size - DIRECTORY_END_SIZE downTo 0).firstOrNull { end.getInt(it) == DIRECTORY_END && it + DIRECTORY_END_SIZE + end.u16(it + 20) == tail.size }
                ?: throw PatchException(R.string.patch_error_not_apk)
            comment = tail.copyOfRange(at + DIRECTORY_END_SIZE, tail.size)
            val count = end.u16(at + 10)
            val size = end.u32(at + 12)
            val start = end.u32(at + 16)
            if (count == MOST_ENTRIES || size > Int.MAX_VALUE || start + size > raw.length()) throw PatchException(R.string.patch_error_not_apk)
            raw.seek(start)
            records = read(ByteArray(size.toInt()).also(raw::readFully), count)
            contentEnd = contentEnd(raw, start)
        }
    }

    private fun read(directory: ByteArray, count: Int): List<Record> {
        val data = ByteBuffer.wrap(directory).order(ByteOrder.LITTLE_ENDIAN)
        var at = 0
        return List(count) {
            if (at + 46 > directory.size || data.getInt(at) != CENTRAL) throw PatchException(R.string.patch_error_not_apk)
            val nameSize = data.u16(at + 28)
            val next = at + 46 + nameSize + data.u16(at + 30) + data.u16(at + 32)
            if (next > directory.size) throw PatchException(R.string.patch_error_not_apk)
            // As Android reads them, whatever their flag says.
            Record(String(directory, at + 46, nameSize, Charsets.UTF_8), directory.copyOfRange(at, next)).also { at = next }
        }
    }

    private fun contentEnd(raw: RandomAccessFile, directory: Long): Long {
        if (directory < 32) return directory
        raw.seek(directory - 24)
        val footer = ByteArray(24).also(raw::readFully)
        if (!footer.copyOfRange(8, 24).contentEquals(SIGNING_BLOCK)) return directory
        val end = directory - ByteBuffer.wrap(footer).order(ByteOrder.LITTLE_ENDIAN).getLong(0) - 8
        if (end !in 0..directory) throw PatchException(R.string.patch_error_not_apk)
        return end
    }
}

internal object ApkZip {
    fun isSignature(name: String) = SIGNATURE.matches(name)

    /** Writes [source] with [files] added, or put in the place of their namesakes. The old signature goes. */
    fun addFiles(source: File, target: File, files: Map<String, Payload>, alive: () -> Unit) {
        val old = ZipDirectory(source)
        val kept = old.records.filter { it.name !in files && !isSignature(it.name) }
        target.outputStream().buffered(BLOCK).use { out ->
            source.inputStream().use { input ->
                val block = ByteArray(BLOCK)
                var left = old.contentEnd
                while (left > 0) {
                    alive()
                    val size = input.read(block, 0, minOf(left, block.size.toLong()).toInt())
                    if (size < 0) throw PatchException(R.string.patch_error_not_apk)
                    out.write(block, 0, size)
                    left -= size
                }
            }
            val zip = PlainZip(out, old.contentEnd)
            kept.forEach { zip.keep(it.bytes) }
            files.forEach { (name, payload) -> zip.add(name, payload, alive) }
            zip.finish(old.comment)
        }
        val now = ZipDirectory(target).records
        val right = now.size == kept.size + files.size &&
            kept.indices.all { now[it].bytes.contentEquals(kept[it].bytes) } &&
            now.drop(kept.size).map { it.name } == files.keys.toList()
        check(right) { "The patched APK lists other files than expected" }
    }
}
