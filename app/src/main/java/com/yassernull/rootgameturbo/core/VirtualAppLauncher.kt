package com.yassernull.rootgameturbo.core

import android.content.Intent
import android.os.Build
import android.provider.Settings
import com.yassernull.rootgameturbo.service.VirtualOverlayService
import top.niunaijun.blackbox.BlackBoxCore
import java.io.File

internal object VirtualAppLauncher {
    // Installation and launch can block on the virtual service; call from a worker thread.
    fun launch(packageName: String) {
        check(Build.VERSION.SDK_INT >= Build.VERSION_CODES.N) { "Virtual mode requires Android 7 or newer" }
        val core = BlackBoxCore.get()
        val hostContext = BlackBoxCore.getContext()
        hostContext.getSharedPreferences("virtual_session", 0).edit().putString("package", packageName).apply()
        val userId = 0
        // The convenience isInstalled() falls back to the phone's PackageManager.
        // Query the virtual service so a real installation cannot skip cloning.
        val packageManager = checkNotNull(BlackBoxCore.getBPackageManager().getServiceWithFallback()) {
            "Virtual package service is unavailable"
        }
        if (!packageManager.isInstalled(packageName, userId)) {
            val installed = core.installPackageAsUser(packageName, userId)
            check(installed.success) { installed.msg ?: "Install failed" }
        }
        check(packageManager.isInstalled(packageName, userId)) { "Virtual installation was not completed" }
        val intent = checkNotNull(BlackBoxCore.getPackageManager().getLaunchIntentForPackage(packageName)) {
            "No launch activity found"
        }
        // Refresh installations created with incomplete component metadata.
        if (packageManager.resolveActivity(intent, 0, null, userId)?.activityInfo == null) {
            val installed = core.installPackageAsUser(packageName, userId)
            check(installed.success) { installed.msg ?: "Install failed" }
        }
        checkNotNull(packageManager.resolveActivity(intent, 0, null, userId)?.activityInfo) {
            "Launch activity is missing from the virtual installation"
        }
        // Graphics libraries cache the renderer. A fresh guest process reads the latest config.
        packageManager.stopPackage(packageName, userId)
        File(hostContext.filesDir, "config").listFiles { file ->
            file.name.startsWith("$packageName.fps.")
        }?.forEach(File::delete)
        val result = BlackBoxCore.getBActivityManager().startActivityAms(userId, intent, null, null, null, -1, 0, null)
        check(result >= 0) { "Virtual activity could not start (code $result)" }
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.M || Settings.canDrawOverlays(hostContext)) {
            hostContext.startService(Intent(hostContext, VirtualOverlayService::class.java))
        }
    }
}
