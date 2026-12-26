// Where the patched copy of a game is saved: in the folder of the file it came from
package com.yassernull.robiangameturbo.core.patch

import android.content.ContentValues
import android.content.Context
import android.net.Uri
import android.os.Build
import android.provider.DocumentsContract
import android.provider.MediaStore
import com.yassernull.robiangameturbo.R
import java.io.OutputStream

/**
 * A folder the patched copy can be written in. Android lets this app write only
 * where the user allowed it: a folder they chose once ([Folder]), or Download
 * through the media store from Android 10 ([Downloads]).
 */
internal sealed interface PatchTarget {
    data class Folder(val tree: Uri, val parent: String) : PatchTarget

    data object Downloads : PatchTarget
}

/** A file being written, deleted again if the work does not finish. */
internal class PatchOutputFile(val uri: Uri, private val pending: Boolean) {
    fun open(context: Context): OutputStream = context.contentResolver.openOutputStream(uri, "wt") ?: throw PatchException(R.string.patch_error_write)

    fun finish(context: Context) {
        if (pending && Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q) {
            context.contentResolver.update(uri, ContentValues().apply { put(MediaStore.MediaColumns.IS_PENDING, 0) }, null, null)
        }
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

    /** The folder of [source] as a document of the phone's storage, or null for files of other apps. */
    fun folderOf(source: Uri): Uri? = folderId(source)?.let { DocumentsContract.buildDocumentUri(STORAGE, it) }

    /**
     * Where the copy of [source] can go beside it, or null when the user has
     * to allow its folder first.
     */
    fun target(context: Context, source: Uri): PatchTarget? {
        val folder = folderId(source)
        if (folder != null) {
            context.contentResolver.persistedUriPermissions.filter { it.isWritePermission && it.uri.authority == STORAGE }.forEach { allowed ->
                val tree = runCatching { DocumentsContract.getTreeDocumentId(allowed.uri) }.getOrNull() ?: return@forEach
                if (folder == tree || folder.startsWith(if (tree.endsWith(':')) tree else "$tree/")) return PatchTarget.Folder(allowed.uri, folder)
            }
        }
        // Download itself cannot be allowed as a folder from Android 11; the media store writes there.
        val inDownload = source.authority == DOWNLOADS || folder?.substringAfter(':') == "Download"
        return if (inDownload) fallback() else null
    }

    /** Download, when the media store can write there; otherwise null. */
    fun fallback(): PatchTarget? = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q) PatchTarget.Downloads else null

    fun create(context: Context, target: PatchTarget, name: String): PatchOutputFile = when (target) {
        is PatchTarget.Folder -> {
            val parent = DocumentsContract.buildDocumentUriUsingTree(target.tree, target.parent)
            val made = DocumentsContract.createDocument(context.contentResolver, parent, "application/octet-stream", name)
            PatchOutputFile(made ?: throw PatchException(R.string.patch_error_write), pending = false)
        }
        PatchTarget.Downloads -> {
            if (Build.VERSION.SDK_INT < Build.VERSION_CODES.Q) throw PatchException(R.string.patch_error_write)
            val values = ContentValues().apply {
                put(MediaStore.MediaColumns.DISPLAY_NAME, name)
                put(MediaStore.MediaColumns.MIME_TYPE, "application/octet-stream")
                put(MediaStore.MediaColumns.IS_PENDING, 1)
            }
            val made = context.contentResolver.insert(MediaStore.Downloads.EXTERNAL_CONTENT_URI, values)
            PatchOutputFile(made ?: throw PatchException(R.string.patch_error_write), pending = true)
        }
    }

    // "primary:Download/game.apk" is in "primary:Download"; "primary:game.apk" in "primary:".
    private fun folderId(source: Uri): String? {
        if (source.authority != STORAGE) return null
        val id = runCatching { DocumentsContract.getDocumentId(source) }.getOrNull() ?: return null
        return if ('/' in id) id.substringBeforeLast('/') else id.substringBefore(':') + ":"
    }
}

/** The name of the patched copy of a file: of the same kind, as Android and installers go by it. */
internal fun outputName(name: String): String {
    val dot = name.lastIndexOf('.').takeIf { it > 0 } ?: return "${name}_patched.apk"
    return name.substring(0, dot) + "_patched" + name.substring(dot)
}
