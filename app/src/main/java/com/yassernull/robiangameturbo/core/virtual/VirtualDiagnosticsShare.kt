package com.yassernull.robiangameturbo.core.virtual

import android.app.Activity
import android.content.Intent
import android.util.Log
import android.widget.Toast
import androidx.core.content.FileProvider
import com.yassernull.robiangameturbo.R

fun shareVirtualDiagnostics(activity: Activity) {
    Thread {
        val result = runCatching { VirtualSessionLog.createExport(activity.applicationContext) }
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
