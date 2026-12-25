package com.yassernull.robiangameturbo.ui.components

import androidx.compose.foundation.layout.Row
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.ui.res.stringResource
import com.yassernull.robiangameturbo.R

@Composable
fun virtualCrashDialog(report: String, onCopy: () -> Unit, onShare: () -> Unit, onDismiss: () -> Unit) {
    AlertDialog(
        onDismissRequest = onDismiss,
        title = { Text(stringResource(R.string.virtual_crash_title)) },
        text = {
            DiagnosticText(report)
        },
        confirmButton = {
            TextButton(onClick = onCopy) { Text(stringResource(R.string.virtual_crash_copy)) }
        },
        dismissButton = {
            Row {
                TextButton(onClick = onShare) { Text(stringResource(R.string.virtual_crash_share)) }
                TextButton(onClick = onDismiss) { Text(stringResource(R.string.virtual_crash_close)) }
            }
        },
    )
}
