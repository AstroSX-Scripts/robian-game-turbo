package com.yassernull.robiangameturbo.core.virtual

import android.app.Activity
import android.content.Context
import android.content.Intent
import android.os.Handler
import android.os.Looper
import android.util.Log
import android.widget.Toast
import androidx.core.content.FileProvider
import com.yassernull.robiangameturbo.R
import java.io.File

/** Shares the latest session's diagnostics as a zip. */
fun shareVirtualDiagnostics(activity: Activity) = shareExport(activity) { VirtualSessionLog.createExport(activity.applicationContext) }

/** Shares the zip of one saved [session], from a screen or from the floating menu. */
fun shareSessionLog(context: Context, session: VirtualSessionLog.SavedSession) =
    shareExport(context) { VirtualSessionLog.exportSession(context.applicationContext, session) }

// Makes the zip off the main thread, then opens the share sheet with it. Outside
// a screen (the floating menu) the sheet opens as a task of its own.
private fun shareExport(context: Context, export: () -> File) {
    Thread {
        val result = runCatching(export)
        Handler(Looper.getMainLooper()).post {
            result.onSuccess { file ->
                runCatching {
                    val uri = FileProvider.getUriForFile(context, "${context.packageName}.diagnostics", file)
                    val intent = Intent(Intent.ACTION_SEND).apply {
                        type = "application/zip"
                        putExtra(Intent.EXTRA_STREAM, uri)
                        addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)
                    }
                    val chooser = Intent.createChooser(intent, null)
                    if (context !is Activity) chooser.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
                    context.startActivity(chooser)
                }.onFailure { error ->
                    Log.e("VirtualDiagnostics", "Could not share diagnostics", error)
                    Toast.makeText(context, error.message ?: context.getString(R.string.diagnostics_share_failed), Toast.LENGTH_LONG).show()
                }
            }.onFailure { error ->
                Log.e("VirtualDiagnostics", "Could not export diagnostics", error)
                Toast.makeText(context, error.message ?: context.getString(R.string.diagnostics_export_failed), Toast.LENGTH_LONG).show()
            }
        }
    }.start()
}
