// The home screen's buttons: clear circles that blur the background behind them
package com.yassernull.robiangameturbo.ui.components

import androidx.compose.animation.core.animateFloatAsState
import androidx.compose.animation.core.tween
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.combinedClickable
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.material3.LocalContentColor
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.ripple
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.getValue
import androidx.compose.runtime.remember
import androidx.compose.runtime.staticCompositionLocalOf
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Shape
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import com.kyant.backdrop.Backdrop
import com.kyant.backdrop.drawBackdrop
import com.kyant.backdrop.effects.blur

/** What the home screen's buttons blur: the background layer, or null where there is none. */
internal val LocalGlassBackdrop = staticCompositionLocalOf<Backdrop?> { null }

// How much the background is blurred behind a button, and how much of the
// text color tints it so the button shows on a plain background too.
private val GLASS_BLUR = 12.dp
private const val GLASS_TINT_ALPHA = .12f
private const val GLASS_EDGE_ALPHA = .2f

/**
 * A clear button over [LocalGlassBackdrop], in the text color and not the
 * theme's accent: the background shows through it, blurred. A disabled button
 * fades its content, smoothly. [onLongClick], when given, runs on a long press.
 */
@Composable
internal fun glassButton(
    onClick: () -> Unit,
    modifier: Modifier = Modifier,
    size: Dp = 48.dp,
    shape: Shape = CircleShape,
    enabled: Boolean = true,
    interactionSource: MutableInteractionSource? = null,
    onLongClick: (() -> Unit)? = null,
    content: @Composable () -> Unit,
) {
    val tint = MaterialTheme.colorScheme.onBackground
    val backdrop = LocalGlassBackdrop.current
    val press = interactionSource ?: remember { MutableInteractionSource() }
    val contentAlpha by animateFloatAsState(if (enabled) 1f else DISABLED_ALPHA, tween(350), label = "glassContent")
    Box(
        modifier.size(size)
            .then(
                if (backdrop == null) {
                    Modifier.background(tint.copy(alpha = GLASS_TINT_ALPHA), shape)
                } else {
                    Modifier.drawBackdrop(
                        backdrop = backdrop,
                        shape = { shape },
                        effects = { blur(GLASS_BLUR.toPx()) },
                        onDrawSurface = { drawRect(tint.copy(alpha = GLASS_TINT_ALPHA)) },
                    )
                },
            )
            .clip(shape)
            .border(1.dp, tint.copy(alpha = GLASS_EDGE_ALPHA), shape)
            .combinedClickable(
                interactionSource = press,
                indication = ripple(color = tint),
                enabled = enabled,
                role = Role.Button,
                onLongClick = onLongClick,
                onClick = onClick,
            ),
        contentAlignment = Alignment.Center,
    ) {
        CompositionLocalProvider(LocalContentColor provides tint.copy(alpha = contentAlpha)) { content() }
    }
}
