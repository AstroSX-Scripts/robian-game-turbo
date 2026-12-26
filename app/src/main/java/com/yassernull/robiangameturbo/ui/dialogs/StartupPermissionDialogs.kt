package com.yassernull.robiangameturbo.ui.dialogs

import android.Manifest
import android.content.Context
import android.content.Intent
import android.content.pm.PackageManager
import android.net.Uri
import android.os.Build
import android.os.Environment
import android.provider.Settings
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.stringResource
import com.yassernull.robiangameturbo.R

private const val ASK_OVERLAY = 0
private const val ASK_FILES = 1
private const val ASKED_ALL = 2

/**
 * Once the home screen is shown ([ready]), asks in turn for the two
 * permissions the app needs and doesn't have yet: first to display over other
 * apps, for the floating settings menu inside games, then for files. Each
 * dialog has OK, which opens the permission's screen, and No. They come back
 * the next time the app opens while a permission is still missing.
 */
@Composable
fun startupPermissionDialogs(ready: Boolean) {
    val context = LocalContext.current
    var step by rememberSaveable { mutableIntStateOf(ASK_OVERLAY) }
    val storageRequest = rememberLauncherForActivityResult(ActivityResultContracts.RequestMultiplePermissions()) { }
    // Skip what is already allowed.
    LaunchedEffect(ready, step) {
        if (!ready) return@LaunchedEffect
        if (step == ASK_OVERLAY && canDrawOverApps(context)) step = ASK_FILES
        if (step == ASK_FILES && hasFilesAccess(context)) step = ASKED_ALL
    }
    if (!ready) return
    when {
        step == ASK_OVERLAY && !canDrawOverApps(context) -> permissionDialog(
            title = stringResource(R.string.overlay_permission_title),
            message = stringResource(R.string.overlay_permission_message),
            onOk = {
                step = ASK_FILES
                openSettings(context, Settings.ACTION_MANAGE_OVERLAY_PERMISSION)
            },
            onNo = { step = ASK_FILES },
        )
        step == ASK_FILES && !hasFilesAccess(context) -> permissionDialog(
            title = stringResource(R.string.files_permission_title),
            message = stringResource(R.string.files_permission_message),
            onOk = {
                step = ASKED_ALL
                if (Build.VERSION.SDK_INT >= 30) {
                    if (!openSettings(context, Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION)) {
                        openSettings(context, Settings.ACTION_MANAGE_ALL_FILES_ACCESS_PERMISSION, withPackage = false)
                    }
                } else {
                    storageRequest.launch(arrayOf(Manifest.permission.READ_EXTERNAL_STORAGE, Manifest.permission.WRITE_EXTERNAL_STORAGE))
                }
            },
            onNo = { step = ASKED_ALL },
        )
    }
}

@Composable
private fun permissionDialog(title: String, message: String, onOk: () -> Unit, onNo: () -> Unit) {
    AlertDialog(
        containerColor = MaterialTheme.colorScheme.surface,
        onDismissRequest = onNo,
        title = { Text(title) },
        text = { Text(message) },
        confirmButton = { TextButton(onClick = onOk) { Text(stringResource(R.string.action_ok)) } },
        dismissButton = { TextButton(onClick = onNo) { Text(stringResource(R.string.action_no)) } },
    )
}

private fun canDrawOverApps(context: Context): Boolean = Settings.canDrawOverlays(context)

private fun hasFilesAccess(context: Context): Boolean = if (Build.VERSION.SDK_INT >= 30) {
    Environment.isExternalStorageManager()
} else {
    context.checkSelfPermission(Manifest.permission.READ_EXTERNAL_STORAGE) == PackageManager.PERMISSION_GRANTED
}

// Opens a permission screen in system settings, for this app when [withPackage]; false if it can't be opened.
private fun openSettings(context: Context, action: String, withPackage: Boolean = true): Boolean = runCatching {
    val intent = Intent(action).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
    if (withPackage) intent.data = Uri.parse("package:${context.packageName}")
    context.startActivity(intent)
}.isSuccess
