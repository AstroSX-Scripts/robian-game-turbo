package com.yassernull.nullgameturbo.core

import android.Manifest
import android.app.AlertDialog
import android.content.Intent
import android.content.pm.PackageManager
import android.content.pm.PermissionInfo
import android.net.Uri
import android.os.Build
import android.os.Environment
import android.provider.Settings
import androidx.activity.ComponentActivity
import androidx.activity.result.contract.ActivityResultContracts
import com.yassernull.nullgameturbo.R

/** Requests storage access and the host UID permissions needed by a guest before launch. */
internal class VirtualPermissionGate(private val activity: ComponentActivity) {
    private data class Pending(
        val runtime: List<String>,
        val backgroundLocation: Boolean,
        val allFiles: Boolean,
        val onReady: () -> Unit,
        val onError: (String) -> Unit,
    )

    private var pending: Pending? = null
    private var waitingForSettings: String? = null
    private var shizukuAsked = false
    private val runtimeLauncher = activity.registerForActivityResult(ActivityResultContracts.RequestMultiplePermissions()) {
        val request = pending ?: return@registerForActivityResult
        val denied = request.runtime.filterNot(::granted)
        if (denied.isEmpty()) requestNext() else deny(denied)
    }
    private val backgroundLauncher = activity.registerForActivityResult(ActivityResultContracts.RequestPermission()) {
        if (granted(Manifest.permission.ACCESS_BACKGROUND_LOCATION)) {
            requestNext()
        } else {
            deny(listOf(Manifest.permission.ACCESS_BACKGROUND_LOCATION))
        }
    }
    private val settingsLauncher = activity.registerForActivityResult(ActivityResultContracts.StartActivityForResult()) {
        val permission = waitingForSettings
        waitingForSettings = null
        if (permission == null) return@registerForActivityResult
        if (specialGranted(permission)) requestNext() else deny(listOf(permission))
    }

    @Suppress("DEPRECATION")
    fun request(packageName: String, onReady: () -> Unit, onError: (String) -> Unit) {
        if (pending != null) {
            onError(activity.getString(R.string.virtual_permission_request_busy))
            return
        }
        val manager = activity.packageManager
        val requested = try {
            manager.getPackageInfo(packageName, PackageManager.GET_PERMISSIONS).requestedPermissions.orEmpty().toSet()
        } catch (error: PackageManager.NameNotFoundException) {
            onError(error.message ?: packageName)
            return
        }
        val hostPermissions = manager.getPackageInfo(activity.packageName, PackageManager.GET_PERMISSIONS)
            .requestedPermissions.orEmpty().toSet()
        val runtime = requested.filter { permission ->
            permission != Manifest.permission.ACCESS_BACKGROUND_LOCATION && isDangerous(permission)
        }.toMutableSet()
        // Legacy storage requests cannot be granted to a modern host on Android 13+.
        // Ask for the equivalent media access instead, only when the guest requested storage.
        if (Build.VERSION.SDK_INT >= 33 &&
            requested.any {
                it == Manifest.permission.READ_EXTERNAL_STORAGE || it == Manifest.permission.WRITE_EXTERNAL_STORAGE
            }
        ) {
            runtime.remove(Manifest.permission.READ_EXTERNAL_STORAGE)
            runtime.remove(Manifest.permission.WRITE_EXTERNAL_STORAGE)
            runtime.addAll(
                listOf(
                    Manifest.permission.READ_MEDIA_IMAGES,
                    Manifest.permission.READ_MEDIA_VIDEO,
                    Manifest.permission.READ_MEDIA_AUDIO,
                ),
            )
        }
        if (Build.VERSION.SDK_INT >= 33) {
            runtime.add(Manifest.permission.READ_MEDIA_IMAGES)
        } else {
            runtime.add(Manifest.permission.READ_EXTERNAL_STORAGE)
        }
        if (Build.VERSION.SDK_INT <= 28) {
            runtime.add(Manifest.permission.WRITE_EXTERNAL_STORAGE)
        } else {
            runtime.remove(Manifest.permission.WRITE_EXTERNAL_STORAGE)
        }
        val unsupported = runtime.firstOrNull { it.startsWith("android.permission.") && it !in hostPermissions }
        if (unsupported != null) {
            onError(activity.getString(R.string.virtual_permission_missing, unsupported))
            return
        }
        shizukuAsked = false
        pending = Pending(
            runtime = runtime.filter { it in hostPermissions },
            backgroundLocation = Build.VERSION.SDK_INT >= 29 && Manifest.permission.ACCESS_BACKGROUND_LOCATION in requested,
            allFiles = Build.VERSION.SDK_INT >= 30,
            onReady = onReady,
            onError = onError,
        )
        requestNext()
    }

    private fun requestNext() {
        val request = pending ?: return
        val missing = request.runtime.filterNot(::granted)
        if (missing.isNotEmpty()) {
            val ask = { runtimeLauncher.launch(missing.toTypedArray()) }
            if (missing.any(activity::shouldShowRequestPermissionRationale)) {
                AlertDialog.Builder(activity)
                    .setTitle(R.string.virtual_permission_title)
                    .setMessage(activity.getString(R.string.virtual_permission_rationale, labels(missing)))
                    .setPositiveButton(R.string.virtual_permission_continue) { _, _ -> ask() }
                    .setNegativeButton(android.R.string.cancel) { _, _ -> fail(activity.getString(R.string.virtual_permission_denied, labels(missing))) }
                    .show()
            } else {
                ask()
            }
            return
        }
        if (request.backgroundLocation && !granted(Manifest.permission.ACCESS_BACKGROUND_LOCATION)) {
            if (Build.VERSION.SDK_INT >= 30) {
                openSettings(Manifest.permission.ACCESS_BACKGROUND_LOCATION)
            } else {
                backgroundLauncher.launch(Manifest.permission.ACCESS_BACKGROUND_LOCATION)
            }
            return
        }
        if (!shizukuAsked && ShizukuFileProxy.isEnabled(activity) && ShizukuFileProxy.isAvailable() && !ShizukuFileProxy.hasPermission()) {
            shizukuAsked = true
            ShizukuFileProxy.requestPermission { granted ->
                activity.runOnUiThread {
                    if (!granted) {
                        android.util.Log.w("VirtualPermissionGate", "Shizuku permission was not granted; external data proxy disabled")
                    }
                    requestNext()
                }
            }
            return
        }
        if (request.allFiles && Build.VERSION.SDK_INT >= 30 && !Environment.isExternalStorageManager()) {
            openSettings(Manifest.permission.MANAGE_EXTERNAL_STORAGE)
            return
        }
        pending = null
        request.onReady()
    }

    private fun openSettings(permission: String) {
        val intent = if (permission == Manifest.permission.MANAGE_EXTERNAL_STORAGE && Build.VERSION.SDK_INT >= 30) {
            Intent(Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION, Uri.parse("package:${activity.packageName}"))
        } else {
            Intent(Settings.ACTION_APPLICATION_DETAILS_SETTINGS, Uri.parse("package:${activity.packageName}"))
        }
        val open = {
            waitingForSettings = permission
            try {
                settingsLauncher.launch(intent)
            } catch (_: Exception) {
                waitingForSettings = null
                deny(listOf(permission))
            }
        }
        if (permission == Manifest.permission.MANAGE_EXTERNAL_STORAGE) {
            AlertDialog.Builder(activity)
                .setTitle(R.string.virtual_permission_all_files_title)
                .setMessage(R.string.virtual_permission_all_files_message)
                .setPositiveButton(R.string.virtual_permission_open_settings) { _, _ -> open() }
                .setNegativeButton(android.R.string.cancel) { _, _ ->
                    fail(activity.getString(R.string.virtual_permission_denied, labels(listOf(permission))))
                }
                .show()
        } else {
            open()
        }
    }

    private fun deny(permissions: List<String>) {
        val message = activity.getString(R.string.virtual_permission_denied, labels(permissions))
        val needsSettings = permissions.any {
            it != Manifest.permission.MANAGE_EXTERNAL_STORAGE && !activity.shouldShowRequestPermissionRationale(it)
        }
        fail(message)
        if (needsSettings) {
            AlertDialog.Builder(activity)
                .setTitle(R.string.virtual_permission_title)
                .setMessage(message)
                .setPositiveButton(R.string.virtual_permission_open_settings) { _, _ ->
                    activity.startActivity(
                        Intent(
                            Settings.ACTION_APPLICATION_DETAILS_SETTINGS,
                            Uri.parse("package:${activity.packageName}"),
                        ),
                    )
                }
                .setNegativeButton(android.R.string.cancel, null)
                .show()
        }
    }

    private fun fail(message: String) {
        val callback = pending?.onError
        pending = null
        callback?.invoke(message)
    }

    private fun granted(permission: String): Boolean = activity.checkSelfPermission(permission) == PackageManager.PERMISSION_GRANTED

    private fun specialGranted(permission: String): Boolean = if (permission == Manifest.permission.MANAGE_EXTERNAL_STORAGE && Build.VERSION.SDK_INT >= 30) {
        Environment.isExternalStorageManager()
    } else {
        granted(permission)
    }

    @Suppress("DEPRECATION")
    private fun isDangerous(permission: String): Boolean = try {
        val protection = activity.packageManager.getPermissionInfo(permission, 0).protectionLevel
        protection and PermissionInfo.PROTECTION_MASK_BASE == PermissionInfo.PROTECTION_DANGEROUS
    } catch (_: PackageManager.NameNotFoundException) {
        false
    }

    private fun labels(permissions: List<String>): String = permissions.joinToString(", ") { permission ->
        try {
            @Suppress("DEPRECATION")
            activity.packageManager.getPermissionInfo(permission, 0).loadLabel(activity.packageManager).toString()
        } catch (_: PackageManager.NameNotFoundException) {
            permission.substringAfterLast('.')
        }
    }
}
