package com.yassernull.robiangameturbo.ui.components

import androidx.compose.animation.core.Spring
import androidx.compose.animation.core.animateFloatAsState
import androidx.compose.animation.core.spring
import androidx.compose.foundation.interaction.InteractionSource
import androidx.compose.foundation.interaction.collectIsPressedAsState
import androidx.compose.runtime.getValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.composed
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.platform.LocalLayoutDirection
import androidx.compose.ui.unit.LayoutDirection
import androidx.compose.ui.unit.dp

// Springy, so a quick tap still shows the motion and a release overshoots a little.
private fun <T> pressSpring() = spring<T>(dampingRatio = Spring.DampingRatioMediumBouncy, stiffness = Spring.StiffnessMedium)

/** Shrinks while pressed and springs back when let go. */
internal fun Modifier.pressBounce(interaction: InteractionSource): Modifier = composed {
    val pressed by interaction.collectIsPressedAsState()
    val scale by animateFloatAsState(if (pressed) .86f else 1f, pressSpring(), label = "pressBounce")
    graphicsLayer {
        scaleX = scale
        scaleY = scale
    }
}

/** For settings icons: turns a quarter while pressed, like a dial. */
internal fun Modifier.pressTurn(interaction: InteractionSource): Modifier = composed {
    val pressed by interaction.collectIsPressedAsState()
    val angle by animateFloatAsState(if (pressed) 90f else 0f, pressSpring(), label = "pressTurn")
    graphicsLayer { rotationZ = angle }
}

/** For the exit icon: slides toward the way out while pressed. */
internal fun Modifier.pressSlide(interaction: InteractionSource): Modifier = composed {
    val pressed by interaction.collectIsPressedAsState()
    val outward = if (LocalLayoutDirection.current == LayoutDirection.Rtl) -1f else 1f
    val shift by animateFloatAsState(if (pressed) 1f else 0f, pressSpring(), label = "pressSlide")
    graphicsLayer { translationX = shift * outward * 5.dp.toPx() }
}
