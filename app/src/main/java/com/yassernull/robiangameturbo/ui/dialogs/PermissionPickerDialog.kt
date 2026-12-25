package com.yassernull.robiangameturbo.ui.dialogs

import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.RadioButton
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.unit.dp
import com.yassernull.robiangameturbo.R
import com.yassernull.robiangameturbo.core.PermissionManager

@Composable
fun permissionPickerDialog(selectedMethod: String, onMethodSelected: (String) -> Unit, onDismiss: () -> Unit) {
    AlertDialog(
        onDismissRequest = onDismiss,
        title = { Text(stringResource(R.string.settings_permission)) },
        text = {
            Column {
                listOf("none", "root").forEach { method ->
                    val enabled = method == "none" || PermissionManager.isRootAvailable()
                    Row(Modifier.fillMaxWidth().clickable(enabled = enabled) { onMethodSelected(method) }.padding(vertical = 6.dp), verticalAlignment = Alignment.CenterVertically) {
                        RadioButton(selected = method == selectedMethod, enabled = enabled, onClick = { if (enabled) onMethodSelected(method) })
                        Text(if (method == "none") stringResource(R.string.permission_none) else stringResource(R.string.permission_root), color = if (enabled) MaterialTheme.colorScheme.onSurface else MaterialTheme.colorScheme.onSurface.copy(alpha = .38f))
                    }
                }
            }
        },
        confirmButton = { TextButton(onClick = onDismiss) { Text(stringResource(R.string.action_close)) } },
    )
}
