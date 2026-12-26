package com.yassernull.robiangameturbo.ui.activities.virtualApps

import android.content.ClipData
import android.content.ClipboardManager
import android.content.Context
import android.content.Intent
import android.net.Uri
import android.os.Build
import android.os.Bundle
import android.provider.Settings
import androidx.activity.ComponentActivity
import androidx.activity.compose.setContent
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.ArrowBack
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.Button
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.ListItem
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.Scaffold
import androidx.compose.material3.Text
import androidx.compose.material3.TopAppBar
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.unit.dp
import com.yassernull.robiangameturbo.R
import com.yassernull.robiangameturbo.core.virtual.VirtualAppLauncher
import com.yassernull.robiangameturbo.core.virtual.VirtualPermissionGate
import com.yassernull.robiangameturbo.core.virtual.VirtualSessionLog
import com.yassernull.robiangameturbo.core.virtual.shareVirtualDiagnostics
import com.yassernull.robiangameturbo.services.VirtualOverlayService
import com.yassernull.robiangameturbo.ui.components.DiagnosticText
import com.yassernull.robiangameturbo.ui.components.virtualCrashDialog
import com.yassernull.robiangameturbo.ui.theme.robianGameTurboTheme

private data class VirtualAppCandidate(val packageName: String, val label: String)

@OptIn(ExperimentalMaterial3Api::class)
class VirtualAppsActivity : ComponentActivity() {
    private lateinit var virtualPermissionGate: VirtualPermissionGate
    private var pendingVirtualCrash by mutableStateOf<String?>(null)
    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        virtualPermissionGate = VirtualPermissionGate(this)
        val candidates = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.N) loadCandidates(this) else emptyList()
        setContent {
            robianGameTurboTheme {
                pendingVirtualCrash?.let { report ->
                    virtualCrashDialog(
                        report = report,
                        onCopyDiagnostics = {
                            val clipboard = getSystemService(Context.CLIPBOARD_SERVICE) as ClipboardManager
                            clipboard.setPrimaryClip(ClipData.newPlainText(getString(R.string.virtual_crash_title), report))
                        },
                        onShareFiles = { shareVirtualDiagnostics(this) },
                        onClose = {
                            VirtualSessionLog.markCrashShown(applicationContext)
                            pendingVirtualCrash = null
                        },
                    )
                }
                var startingPackage by remember { mutableStateOf<String?>(null) }
                var error by remember { mutableStateOf<String?>(null) }
                var showLog by remember { mutableStateOf(false) }
                var sessionLog by remember { mutableStateOf("") }

                Scaffold(topBar = {
                    TopAppBar(
                        title = { Text(stringResource(R.string.virtual_apps_title)) },
                        navigationIcon = {
                            IconButton(onClick = { finish() }) {
                                Icon(Icons.AutoMirrored.Filled.ArrowBack, stringResource(R.string.action_back))
                            }
                        },
                    )
                }) { padding ->
                    if (showLog) {
                        AlertDialog(
                            onDismissRequest = { showLog = false },
                            title = { Text(stringResource(R.string.virtual_session_log_title)) },
                            text = { DiagnosticText(sessionLog.ifBlank { stringResource(R.string.session_log_empty) }) },
                            confirmButton = {
                                Button(onClick = {
                                    val clipboard = getSystemService(Context.CLIPBOARD_SERVICE) as ClipboardManager
                                    clipboard.setPrimaryClip(ClipData.newPlainText(getString(R.string.virtual_session_log), sessionLog))
                                }) { Text(stringResource(R.string.action_copy)) }
                            },
                            dismissButton = {
                                Row {
                                    OutlinedButton(onClick = {
                                        Thread {
                                            VirtualSessionLog.stop()
                                            val log = VirtualSessionLog.read(this@VirtualAppsActivity)
                                            runOnUiThread { if (!isDestroyed) sessionLog = log }
                                        }.start()
                                    }) { Text(stringResource(R.string.action_stop_capture)) }
                                    OutlinedButton(onClick = {
                                        sessionLog = ""
                                        showLog = false
                                    }) { Text(stringResource(R.string.action_close)) }
                                }
                            },
                        )
                    }
                    Column(Modifier.fillMaxSize().padding(padding)) {
                        Text(
                            stringResource(R.string.virtual_apps_note),
                            style = MaterialTheme.typography.bodyMedium,
                            color = MaterialTheme.colorScheme.onSurfaceVariant,
                            modifier = Modifier.padding(horizontal = 16.dp, vertical = 8.dp),
                        )
                        Row(Modifier.padding(horizontal = 16.dp)) {
                            Button(onClick = {
                                showLog = true
                                Thread {
                                    val log = VirtualSessionLog.read(this@VirtualAppsActivity)
                                    runOnUiThread { sessionLog = log }
                                }.start()
                            }) { Text(stringResource(R.string.virtual_session_log)) }
                            Spacer(Modifier.width(8.dp))
                            OutlinedButton(onClick = {
                                if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.M && !Settings.canDrawOverlays(this@VirtualAppsActivity)) {
                                    startActivity(Intent(Settings.ACTION_MANAGE_OVERLAY_PERMISSION, Uri.parse("package:$packageName")))
                                } else {
                                    startService(Intent(this@VirtualAppsActivity, VirtualOverlayService::class.java))
                                }
                            }) { Text(stringResource(R.string.floating_controls)) }
                        }
                        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.N) {
                            Text(stringResource(R.string.virtual_mode_unavailable), Modifier.padding(16.dp))
                        } else {
                            LazyColumn {
                                items(candidates, key = { it.packageName }) { app ->
                                    ListItem(
                                        headlineContent = { Text(app.label) },
                                        supportingContent = { Text(app.packageName) },
                                        trailingContent = {
                                            if (startingPackage == app.packageName) {
                                                CircularProgressIndicator(modifier = Modifier.padding(8.dp))
                                            } else {
                                                Button(onClick = {
                                                    startingPackage = app.packageName
                                                    error = null
                                                    virtualPermissionGate.request(app.packageName, {
                                                        startVirtualApp(app.packageName) { result ->
                                                            startingPackage = null
                                                            error = result
                                                        }
                                                    }, { reason ->
                                                        startingPackage = null
                                                        error = reason
                                                    })
                                                }) { Text(stringResource(R.string.virtual_app_start)) }
                                            }
                                        },
                                    )
                                }
                            }
                        }
                        error?.let {
                            Spacer(Modifier.height(8.dp))
                            Text(
                                stringResource(R.string.virtual_app_error, it),
                                color = MaterialTheme.colorScheme.error,
                                modifier = Modifier.padding(horizontal = 16.dp),
                            )
                        }
                    }
                }
            }
        }
    }

    override fun onResume() {
        super.onResume()
        Thread {
            repeat(4) { attempt ->
                if (attempt > 0) Thread.sleep(500)
                val report = runCatching { VirtualSessionLog.pendingCrash(applicationContext) }.getOrNull()
                if (report != null) {
                    runOnUiThread { if (!isDestroyed) pendingVirtualCrash = report }
                    return@Thread
                }
            }
        }.start()
    }

    private fun startVirtualApp(packageName: String, onComplete: (String?) -> Unit) {
        Thread {
            val result = runCatching {
                VirtualAppLauncher.launch(packageName)
                null
            }.getOrElse { it.message ?: it.javaClass.simpleName }
            runOnUiThread { onComplete(result) }
        }.start()
    }

    private companion object {
        @Suppress("DEPRECATION")
        fun loadCandidates(context: Context): List<VirtualAppCandidate> = context.packageManager.getInstalledApplications(0)
            .asSequence()
            .filter { it.packageName != context.packageName }
            .filter { context.packageManager.getLaunchIntentForPackage(it.packageName) != null }
            .map { info ->
                VirtualAppCandidate(
                    info.packageName,
                    context.packageManager.getApplicationLabel(info).toString(),
                )
            }
            .distinctBy(VirtualAppCandidate::packageName)
            .sortedBy { it.label.lowercase() }
            .toList()
    }
}
