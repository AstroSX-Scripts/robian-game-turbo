package com.yassernull.robiangameturbo.ui.components

import androidx.compose.foundation.layout.Row
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.ui.res.stringResource
import com.yassernull.robiangameturbo.R

@Composable
fun virtualCrashDialog(report: String, onCopyDiagnostics: () -> Unit, onShareFiles: () -> Unit, onClose: () -> Unit) {
    AlertDialog(
        containerColor = MaterialTheme.colorScheme.surface,
        onDismissRequest = onClose,
        title = { Text(stringResource(R.string.virtual_crash_title)) },
        text = {
            DiagnosticText(report)
        },
        confirmButton = {
            TextButton(onClick = onCopyDiagnostics) { Text(stringResource(R.string.copy_diagnostics)) }
        },
        dismissButton = {
            Row {
                TextButton(onClick = onShareFiles) { Text(stringResource(R.string.share_files)) }
                TextButton(onClick = onClose) { Text(stringResource(R.string.action_close)) }
            }
        },
    )
}
