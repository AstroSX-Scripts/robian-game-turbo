package com.yassernull.robiangameturbo.virtual

import android.content.Intent
import android.os.Build
import android.provider.Settings
import android.util.Log
import com.yassernull.robiangameturbo.service.VirtualOverlayService
import com.yassernull.robiangameturbo.system.ShizukuFileProxy
import top.niunaijun.blackbox.BlackBoxCore
import top.niunaijun.blackbox.core.HookSwitch
import java.io.File

internal object VirtualAppLauncher {
    private const val TAG = "VirtualAppLauncher"
    private val googlePackages = listOf(
        "com.google.android.gsf",
        "com.google.android.gms",
        "com.android.vending",
    )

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
        // Google APIs query these packages through the virtual package manager.
        // The host installations are intentionally hidden from guest apps because
        // their services cannot authenticate a process running under the host UID.
        val availableGooglePackages = googlePackages.filter { googlePackage ->
            runCatching { hostContext.packageManager.getApplicationInfo(googlePackage, 0) }.isSuccess
        }
        if (availableGooglePackages.size == googlePackages.size) {
            for (googlePackage in googlePackages) {
                if (!packageManager.isInstalled(googlePackage, userId) ||
                    packageManager.getPackageInfo(googlePackage, 0, userId) == null
                ) {
                    val installed = core.installPackageAsUser(googlePackage, userId)
                    check(installed.success) {
                        "Virtual Google service $googlePackage could not be installed: ${installed.msg ?: "unknown error"}"
                    }
                    Log.i(TAG, "Installed $googlePackage in virtual user $userId")
                }
                check(
                    packageManager.isInstalled(googlePackage, userId) &&
                        packageManager.getPackageInfo(googlePackage, 0, userId) != null,
                ) {
                    "Virtual Google service $googlePackage was not registered"
                }
            }
        } else {
            Log.w(TAG, "Virtual Google setup skipped, not on this phone: ${googlePackages - availableGooglePackages.toSet()}")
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
        VirtualSessionLog.start(hostContext, packageName)
        if (HookSwitch.isDisabled()) {
            ShizukuFileProxy.stop(hostContext)
            Log.w(TAG, "All hooks are disabled in Settings: no Shizuku data proxy for $packageName")
        } else if (ShizukuFileProxy.ensureStarted(hostContext, packageName)) {
            Log.i(TAG, "Shizuku external-data proxy is active for $packageName")
        } else {
            Log.w(TAG, "Shizuku external-data proxy unavailable: ${ShizukuFileProxy.error()}")
        }
        val result = BlackBoxCore.getBActivityManager().startActivityAms(userId, intent, null, null, null, -1, 0, null)
        check(result >= 0) { "Virtual activity could not start (code $result)" }
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.M || Settings.canDrawOverlays(hostContext)) {
            hostContext.startService(Intent(hostContext, VirtualOverlayService::class.java))
        }
    }
}
