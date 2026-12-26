// Where the patched copy of a game is saved: in the folder of the file it came from
package com.yassernull.robiangameturbo.core.patch

import android.content.ContentUris
import android.content.ContentValues
import android.content.Context
import android.net.Uri
import android.os.Build
import android.os.Environment
import android.provider.DocumentsContract
import android.provider.MediaStore
import android.provider.OpenableColumns
import com.yassernull.robiangameturbo.R
import java.io.OutputStream

/**
 * A folder the patched copy can be written in. Android lets this app write only
 * where the user allowed it: a folder they chose once ([Folder]), or a folder
 * under Download through the media store from Android 10 ([Downloads]).
 * [folder] is the folder's path on the phone's storage, as "Download/Games".
 */
internal sealed interface PatchTarget {
    val folder: String

    data class Folder(val tree: Uri, val document: String, override val folder: String) : PatchTarget

    data class Downloads(override val folder: String) : PatchTarget
}

/** A file being written, deleted again if the work does not finish. */
internal class PatchOutputFile(private val uri: Uri, private val folder: String, private val pending: Boolean) {
    fun open(context: Context): OutputStream = context.contentResolver.openOutputStream(uri, "wt") ?: throw PatchException(R.string.patch_error_write)

    /**
     * Makes the written file visible and returns its path, as "Download/game_patched.apk".
     * A file that is not there, or empty, is a failure: a file app would not find it.
     */
    fun finish(context: Context): String {
        if (pending && Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q) {
            context.contentResolver.update(uri, ContentValues().apply { put(MediaStore.MediaColumns.IS_PENDING, 0) }, null, null)
        }
        val (name, size) = context.contentResolver.query(uri, arrayOf(OpenableColumns.DISPLAY_NAME, OpenableColumns.SIZE), null, null, null)?.use { row ->
            if (row.moveToFirst()) row.getString(0) to (if (row.isNull(1)) 0L else row.getLong(1)) else null
        } ?: throw PatchException(R.string.patch_error_write)
        if (name.isNullOrEmpty() || size <= 0) throw PatchException(R.string.patch_error_write)
        return if (folder.isEmpty()) name else "$folder/$name"
    }

    fun delete(context: Context) {
        runCatching {
            if (pending) context.contentResolver.delete(uri, null, null) else DocumentsContract.deleteDocument(context.contentResolver, uri)
        }
    }
}

internal object PatchOutput {
    private const val STORAGE = "com.android.externalstorage.documents"
    private const val DOWNLOADS = "com.android.providers.downloads.documents"
    private const val MEDIA = "com.android.providers.media.documents"
    private const val PRIMARY = "primary"
    private const val DOWNLOAD = "Download"

    /**
     * The folder of [source] on the phone's own storage, as "Download/Games",
     * "" for the top of it, or null when it cannot be told. A file can come from
     * the storage itself, from Downloads or from the media pickers, and each
     * names it its own way.
     */
    fun folderOf(context: Context, source: Uri): String? {
        val id = runCatching { DocumentsContract.getDocumentId(source) }.getOrNull()
        val path: String? = when {
            id == null -> null
            source.authority == STORAGE && id.startsWith("$PRIMARY:") -> id.substringAfter(':')
            id.startsWith("raw:") -> id.removePrefix("raw:").let(::storagePath)
            source.authority == DOWNLOADS && id.startsWith("msf:") -> id.removePrefix("msf:").toLongOrNull()?.let { mediaPath(context, it) }
            source.authority == MEDIA -> id.substringAfter(':').toLongOrNull()?.let { mediaPath(context, it) }
            // Old Downloads ids are plain numbers, for files in Download itself.
            source.authority == DOWNLOADS && id.all(Char::isDigit) -> "$DOWNLOAD/"
            else -> null
        } ?: dataPath(context, source)
        return path?.let { if ('/' in it) it.substringBeforeLast('/') else "" }
    }

    /** The folder picker's starting point for [folder]. */
    fun folderUri(folder: String): Uri = DocumentsContract.buildDocumentUri(STORAGE, "$PRIMARY:$folder")

    /**
     * Where the copy of a file in [folder] can go beside it, or null when the
     * user has to allow the folder first.
     */
    fun target(context: Context, folder: String): PatchTarget? {
        val document = "$PRIMARY:$folder"
        context.contentResolver.persistedUriPermissions.filter { it.isWritePermission && it.uri.authority == STORAGE }.forEach { allowed ->
            val tree = runCatching { DocumentsContract.getTreeDocumentId(allowed.uri) }.getOrNull() ?: return@forEach
            if (document == tree || document.startsWith(if (tree.endsWith(':')) tree else "$tree/")) return PatchTarget.Folder(allowed.uri, document, folder)
        }
        // Download cannot be allowed as a folder from Android 11; the media store writes in it and under it.
        val inDownload = folder == DOWNLOAD || folder.startsWith("$DOWNLOAD/")
        return if (inDownload && Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q) PatchTarget.Downloads(folder) else null
    }

    /** The folder the user chose in the folder picker, given as [tree]. */
    fun chosen(tree: Uri): PatchTarget? {
        val document = runCatching { DocumentsContract.getTreeDocumentId(tree) }.getOrNull() ?: return null
        if (tree.authority != STORAGE) return null
        val folder = if (document.startsWith("$PRIMARY:")) document.substringAfter(':') else document
        return PatchTarget.Folder(tree, document, folder)
    }

    /** Download itself, when the media store can write there; otherwise null. */
    fun fallback(): PatchTarget? = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q) PatchTarget.Downloads(DOWNLOAD) else null

    fun create(context: Context, target: PatchTarget, name: String): PatchOutputFile = when (target) {
        is PatchTarget.Folder -> {
            val parent = DocumentsContract.buildDocumentUriUsingTree(target.tree, target.document)
            val made = DocumentsContract.createDocument(context.contentResolver, parent, FILE_TYPE, name)
            PatchOutputFile(made ?: throw PatchException(R.string.patch_error_write), target.folder, pending = false)
        }
        is PatchTarget.Downloads -> {
            if (Build.VERSION.SDK_INT < Build.VERSION_CODES.Q) throw PatchException(R.string.patch_error_write)
            val values = ContentValues().apply {
                put(MediaStore.MediaColumns.DISPLAY_NAME, name)
                put(MediaStore.MediaColumns.MIME_TYPE, FILE_TYPE)
                put(MediaStore.MediaColumns.RELATIVE_PATH, target.folder + "/")
                put(MediaStore.MediaColumns.IS_PENDING, 1)
            }
            val made = context.contentResolver.insert(MediaStore.Downloads.EXTERNAL_CONTENT_URI, values)
            PatchOutputFile(made ?: throw PatchException(R.string.patch_error_write), target.folder, pending = true)
        }
    }

    // A type that names no kind keeps the name's own ending: with a precise type
    // the storage adds that type's ending to a name that does not have it, as
    // an XAPK or APKS would not.
    private const val FILE_TYPE = "application/octet-stream"

    // "/storage/emulated/0/Download/game.apk" is "Download/game.apk".
    private fun storagePath(path: String): String? {
        @Suppress("DEPRECATION")
        val root = Environment.getExternalStorageDirectory().path.trimEnd('/') + "/"
        return path.takeIf { it.startsWith(root) }?.removePrefix(root)
    }

    // The file's folder as the media store knows it.
    private fun mediaPath(context: Context, id: Long): String? {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.Q) return null
        val uri = ContentUris.withAppendedId(MediaStore.Files.getContentUri(MediaStore.VOLUME_EXTERNAL), id)
        return runCatching {
            context.contentResolver.query(uri, arrayOf(MediaStore.MediaColumns.RELATIVE_PATH, MediaStore.MediaColumns.DISPLAY_NAME), null, null, null)?.use { row ->
                if (row.moveToFirst() && !row.isNull(0)) row.getString(0).trimEnd('/') + "/" + row.getString(1).orEmpty() else null
            }
        }.getOrNull()
    }

    // Some file apps tell the file's path in a _data column.
    private fun dataPath(context: Context, source: Uri): String? = runCatching {
        @Suppress("DEPRECATION")
        context.contentResolver.query(source, arrayOf(MediaStore.MediaColumns.DATA), null, null, null)?.use { row ->
            if (row.moveToFirst() && !row.isNull(0)) storagePath(row.getString(0)) else null
        }
    }.getOrNull()
}

/** The name of the patched copy of a file: of the same kind, as Android and installers go by it. */
internal fun outputName(name: String): String {
    val dot = name.lastIndexOf('.').takeIf { it > 0 } ?: return "${name}_patched.apk"
    return name.substring(0, dot) + "_patched" + name.substring(dot)
}
