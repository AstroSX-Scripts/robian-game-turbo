package com.yassernull.robiangameturbo.core.virtual

import android.app.Activity
import android.content.Intent
import android.util.Log
import android.widget.Toast
import androidx.core.content.FileProvider
import com.yassernull.robiangameturbo.R
import java.io.File

/** Shares the latest session's diagnostics as a zip. */
fun shareVirtualDiagnostics(activity: Activity) = shareExport(activity) { VirtualSessionLog.createExport(activity.applicationContext) }

/** Shares the zip of one saved [session]. */
fun shareSessionLog(activity: Activity, session: VirtualSessionLog.SavedSession) =
    shareExport(activity) { VirtualSessionLog.exportSession(activity.applicationContext, session) }

// Makes the zip off the main thread, then opens the share sheet with it.
private fun shareExport(activity: Activity, export: () -> File) {
    Thread {
        val result = runCatching(export)
        activity.runOnUiThread {
            result.onSuccess { file ->
                runCatching {
                    val uri = FileProvider.getUriForFile(activity, "${activity.packageName}.diagnostics", file)
                    val intent = Intent(Intent.ACTION_SEND).apply {
                        type = "application/zip"
                        putExtra(Intent.EXTRA_STREAM, uri)
                        addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)
                    }
                    activity.startActivity(Intent.createChooser(intent, null))
                }.onFailure { error ->
                    Log.e("VirtualDiagnostics", "Could not share diagnostics", error)
                    Toast.makeText(activity, error.message ?: activity.getString(R.string.diagnostics_share_failed), Toast.LENGTH_LONG).show()
                }
            }.onFailure { error ->
                Log.e("VirtualDiagnostics", "Could not export diagnostics", error)
                Toast.makeText(activity, error.message ?: activity.getString(R.string.diagnostics_export_failed), Toast.LENGTH_LONG).show()
            }
        }
    }.start()
}
