// Settings for RGT Tracer watch/break rules with live validation
package com.yassernull.robiangameturbo.ui.components

import androidx.compose.animation.AnimatedContent
import androidx.compose.animation.AnimatedVisibility
import androidx.compose.animation.animateColorAsState
import androidx.compose.animation.animateContentSize
import androidx.compose.animation.expandVertically
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.animation.shrinkVertically
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.BugReport
import androidx.compose.material.icons.filled.CheckCircle
import androidx.compose.material.icons.filled.ErrorOutline
import androidx.compose.material.icons.filled.Memory
import androidx.compose.material3.Icon
import androidx.compose.material3.ListItem
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Switch
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.unit.dp
import com.yassernull.robiangameturbo.R
import com.yassernull.robiangameturbo.trace.RgtTracer
import com.yassernull.robiangameturbo.trace.TraceRules

@Composable
fun traceRulesSettings() {
    val context = LocalContext.current
    var enabled by remember { mutableStateOf(RgtTracer.isEnabled(context)) }
    var text by remember { mutableStateOf(RgtTracer.rules(context)) }
    val parsed = remember(text) { TraceRules.parse(text) }
    val slots = remember(enabled) { RgtTracer.slots(context) }
    ListItem(
        headlineContent = { Text(stringResource(R.string.settings_trace_watch_break)) },
        supportingContent = {
            Text(stringResource(if (enabled) R.string.settings_trace_watch_break_on else R.string.settings_trace_watch_break_off))
        },
        leadingContent = { Icon(Icons.Default.BugReport, null) },
        trailingContent = {
            Switch(checked = enabled, onCheckedChange = {
                enabled = it
                RgtTracer.setEnabled(context, it)
            })
        },
    )
    AnimatedVisibility(visible = enabled, enter = expandVertically() + fadeIn(), exit = shrinkVertically() + fadeOut()) {
        Column(Modifier.fillMaxWidth().padding(horizontal = 16.dp).animateContentSize()) {
            OutlinedTextField(
                value = text,
                onValueChange = {
                    text = it
                    RgtTracer.setRules(context, it)
                },
                modifier = Modifier.fillMaxWidth(),
                label = { Text(stringResource(R.string.settings_trace_rules_label)) },
                placeholder = { Text("break img+0xda92ac log\non img+0xda92ac watch [x0+0x400] w len=8 snapshot", fontFamily = FontFamily.Monospace) },
                textStyle = MaterialTheme.typography.bodySmall.copy(fontFamily = FontFamily.Monospace),
                isError = parsed.errors.isNotEmpty(),
                minLines = 3,
            )
            val statusColor by animateColorAsState(
                if (parsed.errors.isEmpty()) MaterialTheme.colorScheme.primary else MaterialTheme.colorScheme.error,
                label = "traceStatusColor",
            )
            AnimatedContent(targetState = parsed, label = "traceStatus") { result ->
                Column(Modifier.padding(vertical = 6.dp)) {
                    if (result.errors.isEmpty()) {
                        ListItem(
                            headlineContent = {
                                Text(
                                    if (result.rules.isEmpty()) {
                                        stringResource(R.string.settings_trace_rules_empty)
                                    } else {
                                        stringResource(R.string.settings_trace_rules_ok, result.rules.size)
                                    },
                                    color = statusColor,
                                )
                            },
                            leadingContent = { Icon(Icons.Default.CheckCircle, null, tint = statusColor) },
                        )
                    } else {
                        result.errors.forEach { error ->
                            ListItem(
                                headlineContent = { Text(errorText(error), color = statusColor, style = MaterialTheme.typography.bodySmall) },
                                leadingContent = { Icon(Icons.Default.ErrorOutline, null, tint = statusColor) },
                            )
                        }
                    }
                }
            }
            Text(
                stringResource(R.string.settings_trace_rules_help),
                style = MaterialTheme.typography.bodySmall.copy(fontFamily = FontFamily.Monospace),
                color = MaterialTheme.colorScheme.onSurfaceVariant,
            )
            ListItem(
                headlineContent = {
                    Text(
                        slots?.let { stringResource(R.string.settings_trace_slots, it.first, it.second) }
                            ?: stringResource(R.string.settings_trace_slots_unknown),
                    )
                },
                leadingContent = { Icon(Icons.Default.Memory, null) },
            )
        }
    }
}

@Composable
private fun errorText(error: TraceRules.Error): String = stringResource(
    when (error.kind) {
        TraceRules.ErrorKind.UNKNOWN_COMMAND -> R.string.trace_error_unknown_command
        TraceRules.ErrorKind.MISSING_LOCATION -> R.string.trace_error_missing_location
        TraceRules.ErrorKind.BAD_LOCATION -> R.string.trace_error_bad_location
        TraceRules.ErrorKind.BAD_ACTION -> R.string.trace_error_bad_action
        TraceRules.ErrorKind.BAD_LENGTH -> R.string.trace_error_bad_length
        TraceRules.ErrorKind.BAD_COUNT -> R.string.trace_error_bad_count
        TraceRules.ErrorKind.BAD_REGISTER -> R.string.trace_error_bad_register
        TraceRules.ErrorKind.BAD_EXPRESSION -> R.string.trace_error_bad_expression
        TraceRules.ErrorKind.MISSING_WATCH -> R.string.trace_error_missing_watch
        TraceRules.ErrorKind.UNALIGNED -> R.string.trace_error_unaligned
        TraceRules.ErrorKind.DUPLICATE_OPTION -> R.string.trace_error_duplicate_option
    },
    error.line,
    error.token,
)
