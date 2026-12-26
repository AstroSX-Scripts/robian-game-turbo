// The app's entry point: the home screen and the dialogs shown over it
package com.yassernull.robiangameturbo.ui.activities.main

import android.content.ClipData
import android.content.ClipboardManager
import android.content.Context
import android.content.Intent
import android.os.Bundle
import androidx.activity.ComponentActivity
import androidx.activity.compose.setContent
import androidx.compose.material3.MaterialTheme
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import com.yassernull.robiangameturbo.R
import com.yassernull.robiangameturbo.core.managers.LocaleManager
import com.yassernull.robiangameturbo.core.preferences.Preferences
import com.yassernull.robiangameturbo.core.virtual.VirtualMode
import com.yassernull.robiangameturbo.core.virtual.VirtualPermissionGate
import com.yassernull.robiangameturbo.core.virtual.VirtualSessionLog
import com.yassernull.robiangameturbo.core.virtual.shareVirtualDiagnostics
import com.yassernull.robiangameturbo.ui.activities.main.segments.mainContent
import com.yassernull.robiangameturbo.ui.activities.settings.SettingsActivity
import com.yassernull.robiangameturbo.ui.activities.virtualApps.VirtualAppsActivity
import com.yassernull.robiangameturbo.ui.components.appEntrance
import com.yassernull.robiangameturbo.ui.components.applyStatusBarColor
import com.yassernull.robiangameturbo.ui.components.virtualCrashDialog
import com.yassernull.robiangameturbo.ui.dialogs.startupPermissionDialogs
import com.yassernull.robiangameturbo.ui.theme.robianGameTurboTheme

class MainActivity : ComponentActivity() {
    private lateinit var virtualPermissionGate: VirtualPermissionGate
    private var pendingVirtualCrash by mutableStateOf<String?>(null)
    private var currentLanguage = "en"
    private var currentVirtualMode = false

    override fun attachBaseContext(newBase: Context) {
        super.attachBaseContext(LocaleManager.wrap(newBase))
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        currentLanguage = Preferences.getLanguage(this)
        currentVirtualMode = VirtualMode.isOn(this)
        super.onCreate(savedInstanceState)
        virtualPermissionGate = VirtualPermissionGate(this)
        // Virtual mode follows the root module: always on without it, turned off once it shows up.
        Thread {
            if (VirtualMode.refreshModuleState(applicationContext)) runOnUiThread { if (!isDestroyed) recreate() }
        }.start()
        setContent {
            robianGameTurboTheme {
                applyStatusBarColor(MaterialTheme.colorScheme.surface)
                appEntrance { entered ->
                    mainContent(
                        onSettings = { startActivity(Intent(this, SettingsActivity::class.java)) },
                        onVirtualApps = { startActivity(Intent(this, VirtualAppsActivity::class.java)) },
                        onLaunchVirtualApp = { packageName, onReady, onError ->
                            virtualPermissionGate.request(packageName, onReady, onError)
                        },
                        onShareFiles = { shareVirtualDiagnostics(this) },
                        onExit = { finishAndRemoveTask() },
                    )
                    // Once the home screen is in, ask for the permissions the app still needs.
                    startupPermissionDialogs(ready = entered)
                }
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
            }
        }
    }

    override fun onResume() {
        super.onResume()
        val virtualMode = VirtualMode.isOn(this)
        if (Preferences.getLanguage(this) != currentLanguage || virtualMode != currentVirtualMode) {
            recreate()
            return
        }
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
}
