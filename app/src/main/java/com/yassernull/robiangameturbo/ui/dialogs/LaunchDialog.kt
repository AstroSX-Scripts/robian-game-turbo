// How to open a game: shown on a long press of Play
package com.yassernull.robiangameturbo.ui.dialogs

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.material3.FilledTonalButton
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.ui.Modifier
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.unit.dp
import com.yassernull.robiangameturbo.R
import com.yassernull.robiangameturbo.ui.components.appDialog
import com.yassernull.robiangameturbo.ui.components.switchRow

/** Without the root module only the virtual environment can be chosen. */
@Composable
internal fun launchDialog(
    title: String,
    modulePresent: Boolean,
    autoStart: Boolean,
    onAutoStart: (Boolean) -> Unit,
    onOpen: (virtual: Boolean) -> Unit,
    onDismiss: () -> Unit,
) {
    appDialog(
        onDismissRequest = onDismiss,
        title = { Text(title) },
        text = {
            Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
                FilledTonalButton(onClick = { onOpen(true) }, modifier = Modifier.fillMaxWidth()) {
                    Text(stringResource(R.string.launch_virtual))
                }
                FilledTonalButton(onClick = { onOpen(false) }, enabled = modulePresent, modifier = Modifier.fillMaxWidth()) {
                    Text(stringResource(R.string.launch_root))
                }
                switchRow(
                    title = stringResource(R.string.launch_auto_start),
                    checked = autoStart && modulePresent,
                    enabled = modulePresent,
                    note = stringResource(R.string.launch_auto_start_note),
                    onCheckedChange = onAutoStart,
                )
            }
        },
        confirmButton = {
            TextButton(onClick = onDismiss) { Text(stringResource(R.string.action_close)) }
        },
    )
}
