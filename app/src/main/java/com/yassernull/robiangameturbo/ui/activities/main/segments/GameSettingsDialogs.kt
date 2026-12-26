// Dialogs of the home screen: the session log and the custom values of a game's settings
package com.yassernull.robiangameturbo.ui.activities.main.segments

import android.content.ClipData
import android.content.ClipboardManager
import android.content.Context
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.unit.dp
import com.yassernull.robiangameturbo.R
import com.yassernull.robiangameturbo.data.models.customDevicePropKeys
import com.yassernull.robiangameturbo.ui.components.DiagnosticText

@Composable
internal fun sessionLogDialog(log: String, onShareFiles: () -> Unit, onClose: () -> Unit) {
    val context = LocalContext.current
    AlertDialog(
        containerColor = MaterialTheme.colorScheme.surface,
        onDismissRequest = onClose,
        title = { Text(stringResource(R.string.virtual_session_log)) },
        text = { DiagnosticText(log.ifBlank { stringResource(R.string.session_log_empty) }) },
        confirmButton = {
            TextButton(onClick = {
                val clipboard = context.getSystemService(Context.CLIPBOARD_SERVICE) as ClipboardManager
                clipboard.setPrimaryClip(ClipData.newPlainText(context.getString(R.string.virtual_session_log), log))
            }) { Text(stringResource(R.string.action_copy)) }
        },
        dismissButton = {
            Row {
                TextButton(onClick = onShareFiles) { Text(stringResource(R.string.share_files)) }
                TextButton(onClick = onClose) { Text(stringResource(R.string.action_close)) }
            }
        },
    )
}

/** One text field; closing it, by its button or outside it, calls [onClose]. */
@Composable
internal fun textFieldDialog(
    title: String,
    label: String,
    value: String,
    onValueChange: (String) -> Unit,
    onSave: () -> Unit,
    onClose: () -> Unit,
) {
    AlertDialog(
        containerColor = MaterialTheme.colorScheme.surface,
        onDismissRequest = onClose,
        title = { Text(title) },
        text = {
            OutlinedTextField(
                value = value,
                onValueChange = onValueChange,
                label = { Text(label) },
                singleLine = true,
            )
        },
        confirmButton = { TextButton(onClick = onSave) { Text(stringResource(R.string.action_save)) } },
        dismissButton = { TextButton(onClick = onClose) { Text(stringResource(R.string.action_close)) } },
    )
}

@Composable
internal fun customCpuDialog(
    model: String,
    onModelChange: (String) -> Unit,
    manufacturer: String,
    onManufacturerChange: (String) -> Unit,
    cpuInfo: String,
    onCpuInfoChange: (String) -> Unit,
    onSave: () -> Unit,
    onClose: () -> Unit,
) {
    AlertDialog(
        containerColor = MaterialTheme.colorScheme.surface,
        onDismissRequest = onClose,
        title = { Text(stringResource(R.string.custom_cpu_model)) },
        text = {
            Column(Modifier.heightIn(max = 480.dp).verticalScroll(rememberScrollState())) {
                OutlinedTextField(
                    value = model,
                    onValueChange = onModelChange,
                    label = { Text(stringResource(R.string.prop_soc_model)) },
                    singleLine = true,
                    modifier = Modifier.fillMaxWidth(),
                )
                OutlinedTextField(
                    value = manufacturer,
                    onValueChange = onManufacturerChange,
                    label = { Text(stringResource(R.string.prop_soc_manufacturer)) },
                    placeholder = { Text(stringResource(R.string.gpu_vendor_example)) },
                    singleLine = true,
                    modifier = Modifier.fillMaxWidth().padding(top = 8.dp),
                )
                OutlinedTextField(
                    value = cpuInfo,
                    onValueChange = onCpuInfoChange,
                    label = { Text(stringResource(R.string.cpuinfo_path)) },
                    minLines = 8,
                    modifier = Modifier.fillMaxWidth().padding(top = 8.dp),
                )
            }
        },
        confirmButton = { TextButton(onClick = onSave) { Text(stringResource(R.string.action_save)) } },
        dismissButton = { TextButton(onClick = onClose) { Text(stringResource(R.string.action_close)) } },
    )
}

/** A field for each of [customDevicePropKeys]. */
@Composable
internal fun customDeviceDialog(
    values: Map<String, String>,
    onValuesChange: (Map<String, String>) -> Unit,
    onSave: () -> Unit,
    onClose: () -> Unit,
) {
    AlertDialog(
        containerColor = MaterialTheme.colorScheme.surface,
        onDismissRequest = onClose,
        title = { Text(stringResource(R.string.set_props)) },
        text = {
            Column(Modifier.heightIn(max = 480.dp).verticalScroll(rememberScrollState())) {
                customDevicePropKeys.forEach { propName ->
                    Column(Modifier.fillMaxWidth().padding(vertical = 4.dp)) {
                        Text(propName, style = MaterialTheme.typography.labelMedium)
                        OutlinedTextField(
                            value = values[propName].orEmpty(),
                            onValueChange = { value -> onValuesChange(values + (propName to value)) },
                            label = { Text(stringResource(R.string.prop_value)) },
                            singleLine = true,
                            modifier = Modifier.fillMaxWidth(),
                        )
                    }
                }
            }
        },
        confirmButton = { TextButton(onClick = onSave) { Text(stringResource(R.string.action_save)) } },
        dismissButton = { TextButton(onClick = onClose) { Text(stringResource(R.string.action_close)) } },
    )
}
