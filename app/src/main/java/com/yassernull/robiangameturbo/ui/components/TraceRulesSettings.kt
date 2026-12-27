// Settings for Tracer watch/break rules with live validation
package com.yassernull.robiangameturbo.ui.components

import androidx.compose.animation.AnimatedContent
import androidx.compose.animation.AnimatedVisibility
import androidx.compose.animation.animateColorAsState
import androidx.compose.animation.animateContentSize
import androidx.compose.animation.expandVertically
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.animation.shrinkVertically
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.BugReport
import androidx.compose.material.icons.filled.CheckCircle
import androidx.compose.material.icons.filled.Edit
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
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.unit.dp
import com.yassernull.robiangameturbo.R
import com.yassernull.robiangameturbo.core.trace.TraceRules
import com.yassernull.robiangameturbo.core.trace.Tracer
import top.niunaijun.blackbox.core.HookSwitch

/** [game]'s rules. The in-game menu has no keyboard: there [edit] opens a field with the rules and hands back the new ones. */
@Composable
internal fun traceRulesSettings(game: String, edit: ((rules: String, onDone: (String) -> Unit) -> Unit)? = null) {
    val context = LocalContext.current
    val available = remember { Tracer.isAvailable(context) }
    var enabled by remember(game) { mutableStateOf(available && HookSwitch.isOn(context.filesDir, game, HookSwitch.Part.TRACER)) }
    var text by remember(game) { mutableStateOf(Tracer.rules(context.filesDir, game)) }
    val parsed = remember(text) { TraceRules.parse(text) }
    fun save(rules: String) {
        text = rules
        Tracer.setRules(context.filesDir, game, rules)
    }
    val slots = remember(enabled) { Tracer.slots(context) }
    ListItem(
        colors = clearListItem(),
        headlineContent = { Text(stringResource(R.string.settings_tracer)) },
        supportingContent = { Text(stringResource(if (available) R.string.settings_tracer_summary else R.string.settings_tracer_unavailable)) },
        leadingContent = { Icon(Icons.Default.BugReport, null) },
        trailingContent = {
            Switch(checked = enabled, enabled = available, onCheckedChange = { enabled = setPart(context, game, HookSwitch.Part.TRACER, it) })
        },
        modifier = Modifier.alpha(if (available) 1f else DISABLED_ALPHA),
    )
    AnimatedVisibility(visible = enabled, enter = expandVertically() + fadeIn(), exit = shrinkVertically() + fadeOut()) {
        Column(Modifier.fillMaxWidth().padding(horizontal = 16.dp).animateContentSize()) {
            if (edit == null) {
                traceRulesField(text, parsed.errors.isNotEmpty(), ::save)
            } else {
                ListItem(
                    colors = clearListItem(),
                    headlineContent = { Text(stringResource(R.string.settings_trace_rules_label)) },
                    supportingContent = {
                        Text(text.ifBlank { stringResource(R.string.trace_rules_example) }, style = MaterialTheme.typography.bodySmall, fontFamily = FontFamily.Monospace)
                    },
                    trailingContent = { Icon(Icons.Default.Edit, null) },
                    modifier = Modifier.clickable { edit(text, ::save) },
                )
            }
            val statusColor by animateColorAsState(
                if (parsed.errors.isEmpty()) MaterialTheme.colorScheme.primary else MaterialTheme.colorScheme.error,
                label = "traceStatusColor",
            )
            AnimatedContent(targetState = parsed, label = "traceStatus") { result ->
                Column(Modifier.padding(vertical = 6.dp)) {
                    if (result.errors.isEmpty()) {
                        ListItem(
                            colors = clearListItem(),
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
                                colors = clearListItem(),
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
                colors = clearListItem(),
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
internal fun traceRulesField(text: String, isError: Boolean, onChange: (String) -> Unit) = OutlinedTextField(
    value = text,
    onValueChange = onChange,
    modifier = Modifier.fillMaxWidth(),
    label = { Text(stringResource(R.string.settings_trace_rules_label)) },
    placeholder = { Text(stringResource(R.string.trace_rules_example), fontFamily = FontFamily.Monospace) },
    textStyle = MaterialTheme.typography.bodySmall.copy(fontFamily = FontFamily.Monospace),
    isError = isError,
    minLines = 3,
)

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
