package com.yassernull.rootgameturbo.ui.components

import android.content.Context
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Close
import androidx.compose.material3.Card
import androidx.compose.material3.CardDefaults
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.unit.dp
import com.yassernull.rootgameturbo.R

@Composable
internal fun floatingPanel(
    blurred: Boolean,
    onHide: () -> Unit,
    modifier: Modifier = Modifier,
    content: @Composable ColumnScope.() -> Unit,
) {
    val baseColor = MaterialTheme.colorScheme.surfaceContainerHigh
    Card(
        modifier = modifier.fillMaxSize(),
        shape = RoundedCornerShape(24.dp),
        colors = CardDefaults.cardColors(containerColor = baseColor.copy(alpha = if (blurred) .74f else 1f)),
    ) {
        Row(
            modifier = Modifier.fillMaxWidth().padding(start = 18.dp, end = 6.dp, top = 4.dp, bottom = 4.dp),
            verticalAlignment = Alignment.CenterVertically,
        ) {
            Text("Game Turbo", style = MaterialTheme.typography.titleLarge, modifier = Modifier.weight(1f))
            IconButton(onClick = onHide) {
                Icon(Icons.Default.Close, contentDescription = stringResource(R.string.floating_hide))
            }
        }
        HorizontalDivider()
        Column(
            modifier = Modifier.weight(1f).fillMaxWidth()
                .testTag("floating_panel_settings").verticalScroll(rememberScrollState()).padding(18.dp),
            content = content,
        )
    }
}

internal fun floatingFpsText(context: Context, native: Int, generated: Int, displayed: Int): String =
    listOf(
        context.getString(R.string.floating_fps, native),
        context.getString(R.string.floating_generated_fps, generated),
        context.getString(R.string.floating_displayed_fps, if (displayed >= 0) displayed.toString() else "—"),
    ).joinToString("\n")
