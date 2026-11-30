package com.yassernull.rootgameturbo.ui.components

import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.ui.Modifier
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.unit.dp
import com.yassernull.rootgameturbo.R

@Composable
fun virtualCrashDialog(report: String, onCopy: () -> Unit, onShare: () -> Unit, onDismiss: () -> Unit) {
    AlertDialog(
        onDismissRequest = onDismiss,
        title = { Text(stringResource(R.string.virtual_crash_title)) },
        text = {
            Text(
                report,
                Modifier.heightIn(max = 360.dp).verticalScroll(rememberScrollState()),
            )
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
