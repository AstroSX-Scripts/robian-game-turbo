package com.yassernull.rootgameturbo.ui.components

import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.material3.FilterChip
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Switch
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.unit.dp
import com.yassernull.rootgameturbo.R

@Composable
fun frameGenerationSettings(
    values: Map<String, String>,
    virtualMode: Boolean,
    enabled: Boolean = true,
    onSettingChange: (String, String) -> Unit,
) {
    val enabledKey = if (virtualMode) "VIRTUAL_FRAMEGEN_X2" else "NULL_FG"
    val levelKey = if (virtualMode) "VIRTUAL_FRAMEGEN_LEVEL" else "FRAMEGEN_LEVEL"
    val blendingKey = if (virtualMode) "VIRTUAL_FRAMEGEN_BLEND" else "NULL_FG_FRAME_BLENDING"
    val backend = values["FRAMEGEN_BACKEND"].orEmpty()
    val configuredLevel = values[levelKey].orEmpty().removePrefix("x").toIntOrNull()?.takeIf { it in 1..16 } ?: 2
    var generationEnabled by remember(virtualMode, values[enabledKey], backend, values[levelKey]) {
        mutableStateOf(values[enabledKey].toBoolean() || (!virtualMode && configuredLevel > 1 && !backend.equals("Off", true)))
    }
    var level by remember(virtualMode, values[levelKey]) {
        mutableIntStateOf(configuredLevel)
    }
    val algorithmKey = "VIRTUAL_FRAMEGEN_ALGORITHM"
    val algorithms = listOf(
        "Blending" to "Baseline cross-fade, no motion estimation.",
        "Balanced" to "Hierarchical bidirectional flow.",
        "Ultra Dense" to "Denser flow and extra local matching; high GPU cost.",
        "Midpoint" to "Symmetric matching around the intermediate position.",
        "Temporal" to "Uses motion from the previous real-frame pair.",
        "Predictive" to "Experimental future-frame extrapolation.",
        "Camera" to "Coherent screen-space camera translation with local residual checks.",
        "UI Animation" to "Motion-aligned fades and local scale/translation.",
        "Layer-aware" to "Inferred local motion regions, not actual game layers.",
        "Hybrid" to "Camera, local motion and fade-aware synthesis.",
        "Debug" to "Synthetic frames only: green motion, blue fade, red fallback.",
    )
    var algorithm by remember(values[algorithmKey], values[blendingKey]) {
        mutableIntStateOf(values[algorithmKey]?.toIntOrNull()?.takeIf { it in algorithms.indices }
            ?: if (values[blendingKey].toBoolean()) 0 else 1)
    }
    var blendingEnabled by remember(virtualMode, values[blendingKey]) {
        mutableStateOf(values[blendingKey]?.toBoolean() ?: false)
    }

    fun saveRootGenerator(active: Boolean, selectedLevel: Int) {
        onSettingChange("FRAMEGEN_LEVEL", "x$selectedLevel")
        if (active && selectedLevel == 2) {
            onSettingChange("FRAMEGEN_BACKEND", "Off")
            onSettingChange("NULL_FG", "true")
        } else if (active) {
            onSettingChange("NULL_FG", "false")
            onSettingChange("FRAMEGEN_BACKEND", "LSFG")
        } else {
            onSettingChange("NULL_FG", "false")
            onSettingChange("FRAMEGEN_BACKEND", "Off")
        }
    }
    Column(Modifier.fillMaxWidth().padding(vertical = 8.dp)) {
        Text(
            stringResource(R.string.frame_generation_title),
            style = MaterialTheme.typography.titleLarge,
            color = MaterialTheme.colorScheme.primary,
        )
        Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
            Text(stringResource(R.string.frame_generation_enable), modifier = Modifier.weight(1f))
            Switch(
                checked = generationEnabled,
                enabled = enabled,
                onCheckedChange = {
                    generationEnabled = it
                    if (virtualMode) onSettingChange(enabledKey, it.toString()) else saveRootGenerator(it, level)
                },
            )
        }
        Text(stringResource(R.string.frame_generation_level), style = MaterialTheme.typography.titleMedium, modifier = Modifier.padding(top = 8.dp))
        for (choices in listOf(listOf(2, 4), listOf(8, 16))) {
            Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
                for (choice in choices) {
                    FilterChip(
                        selected = level == choice,
                        onClick = {
                            level = choice
                            if (virtualMode) {
                                onSettingChange(levelKey, choice.toString())
                            } else {
                                saveRootGenerator(generationEnabled, choice)
                            }
                        },
                        label = { Text("x$choice") },
                        enabled = enabled,
                        modifier = Modifier.padding(end = 8.dp),
                    )
                }
            }
        }
        if (virtualMode) {
            Text("Generation algorithm", style = MaterialTheme.typography.titleMedium,
                modifier = Modifier.padding(top = 8.dp))
            for (pair in algorithms.indices.chunked(2)) {
                Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
                    for (choice in pair) {
                        FilterChip(selected = algorithm == choice, enabled = enabled,
                            onClick = { algorithm = choice; onSettingChange(algorithmKey, choice.toString()) },
                            label = { Text(algorithms[choice].first) },
                            modifier = Modifier.weight(1f).padding(end = 4.dp))
                    }
                }
            }
            Text(algorithms[algorithm].second, style = MaterialTheme.typography.bodySmall,
                color = MaterialTheme.colorScheme.onSurfaceVariant)
            Text("Neural FG: unavailable (no inference runtime/model installed).",
                style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.onSurfaceVariant)
            if (algorithm == 5) Text("Predictive requires direct GLES or compatible Vulkan; otherwise Temporal is used.",
                style = MaterialTheme.typography.bodySmall)
        } else Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
            Text(stringResource(R.string.frame_generation_blending), modifier = Modifier.weight(1f))
            Switch(
                checked = blendingEnabled,
                enabled = enabled && generationEnabled && (virtualMode || (level == 2 && values["NULL_FG"].toBoolean())),
                onCheckedChange = {
                    blendingEnabled = it
                    onSettingChange(blendingKey, it.toString())
                },
            )
        }
        Text(
            stringResource(if (virtualMode) R.string.frame_generation_virtual_note else R.string.frame_generation_nullfg_note),
            style = MaterialTheme.typography.bodySmall,
            color = MaterialTheme.colorScheme.onSurfaceVariant,
        )
    }
}
