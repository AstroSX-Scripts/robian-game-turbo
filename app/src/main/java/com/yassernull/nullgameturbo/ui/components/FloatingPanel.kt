package com.yassernull.nullgameturbo.ui.components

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
import androidx.compose.material3.LocalContentColor
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.unit.dp
import com.yassernull.nullgameturbo.R

@Composable
internal fun floatingPanel(
    blurred: Boolean,
    onHide: () -> Unit,
    modifier: Modifier = Modifier,
    content: @Composable ColumnScope.() -> Unit,
) {
    val colors = MaterialTheme.colorScheme
    // With the backdrop blurred behind it the panel is a light tint of the theme's surface;
    // without blur (older Android, battery saver) it stays nearly opaque so text stays readable.
    // The text takes the theme's color for that surface, so it always contrasts with the tint.
    val tint = colors.surface.copy(alpha = if (blurred) BLURRED_TINT_ALPHA else UNBLURRED_TINT_ALPHA)
    Card(
        modifier = modifier.fillMaxSize(),
        shape = RoundedCornerShape(24.dp),
        colors = CardDefaults.cardColors(containerColor = tint, contentColor = colors.onSurface),
    ) {
        Row(
            modifier = Modifier.fillMaxWidth().padding(start = 18.dp, end = 6.dp, top = 4.dp, bottom = 4.dp),
            verticalAlignment = Alignment.CenterVertically,
        ) {
            Text(stringResource(R.string.app_name), style = MaterialTheme.typography.titleLarge, modifier = Modifier.weight(1f))
            IconButton(onClick = onHide) {
                Icon(Icons.Default.Close, contentDescription = stringResource(R.string.floating_hide))
            }
        }
        HorizontalDivider()
        CompositionLocalProvider(LocalContentColor provides colors.onSurface, LocalShowSettingNotes provides false) {
            Column(
                modifier = Modifier.weight(1f).fillMaxWidth()
                    .testTag("floating_panel_settings").verticalScroll(rememberScrollState()).padding(18.dp),
                content = content,
            )
        }
    }
}

/** Share of the panel's surface color drawn over the blurred game (the rest is see-through). */
private const val BLURRED_TINT_ALPHA = .3f
private const val UNBLURRED_TINT_ALPHA = .9f

/** Backdrop blur strength of the floating panel: 80% of [FLOATING_PANEL_MAX_BLUR_DP]. */
internal const val FLOATING_PANEL_BLUR = .8f
internal const val FLOATING_PANEL_MAX_BLUR_DP = 40

/** "fps : 60", or with frame generation the frames shown in total: "fps : 120 (generated 60)". */
internal fun floatingFpsText(context: Context, native: Int, generated: Int?, frameMs: Double? = null): String {
    val fps = if (generated == null) {
        context.getString(R.string.floating_fps, native)
    } else {
        context.getString(R.string.floating_fps_generated, native + generated, generated)
    }
    return if (frameMs == null) fps else fps + "\n" + context.getString(R.string.floating_ms, frameMs)
}
