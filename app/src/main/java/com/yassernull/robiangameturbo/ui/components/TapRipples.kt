package com.yassernull.robiangameturbo.ui.components

import androidx.compose.animation.core.Animatable
import androidx.compose.animation.core.AnimationVector1D
import androidx.compose.animation.core.FastOutSlowInEasing
import androidx.compose.animation.core.tween
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.foundation.gestures.waitForUpOrCancellation
import androidx.compose.material3.MaterialTheme
import androidx.compose.runtime.Composable
import androidx.compose.runtime.Stable
import androidx.compose.runtime.mutableStateListOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.input.pointer.PointerEventPass
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.unit.dp
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.launch
import kotlin.math.PI
import kotlin.math.cos
import kotlin.math.sin

// At most this many ripples at once, so tapping fast stays smooth.
private const val MAX_RIPPLES = 6
private const val SPARKS = 8

internal class TapRipple(val center: Offset, val progress: Animatable<Float, AnimationVector1D>)

/** The ripples that taps on the empty background leave behind. */
@Stable
internal class TapRippleState(private val scope: CoroutineScope) {
    val ripples = mutableStateListOf<TapRipple>()

    fun add(at: Offset) {
        if (ripples.size >= MAX_RIPPLES) ripples.removeAt(0)
        val ripple = TapRipple(at, Animatable(0f))
        ripples += ripple
        scope.launch {
            ripple.progress.animateTo(1f, tween(750, easing = FastOutSlowInEasing))
            ripples -= ripple
        }
    }
}

@Composable
internal fun rememberTapRippleState(): TapRippleState {
    val scope = rememberCoroutineScope()
    return remember { TapRippleState(scope) }
}

/**
 * Leaves a ripple where the user taps the background. It listens after the
 * screen's own controls, so a tap that a button, a game or the carousel used
 * (including a swipe) leaves no ripple.
 */
internal fun Modifier.backgroundTaps(state: TapRippleState): Modifier = pointerInput(state) {
    awaitEachGesture {
        val down = awaitFirstDown(requireUnconsumed = false, pass = PointerEventPass.Final)
        val up = waitForUpOrCancellation(PointerEventPass.Final) ?: return@awaitEachGesture
        if ((up.position - down.position).getDistance() <= viewConfiguration.touchSlop) state.add(up.position)
    }
}

/** Draws each ripple: a ring that spreads and fades, a soft glow, and sparks flying out. */
@Composable
internal fun tapRipples(state: TapRippleState, modifier: Modifier = Modifier) {
    val colors = MaterialTheme.colorScheme
    Canvas(modifier) {
        val ring = 56.dp.toPx()
        val glow = 34.dp.toPx()
        val reach = 64.dp.toPx()
        for (ripple in state.ripples) {
            val p = ripple.progress.value
            val fade = 1f - p
            drawCircle(colors.primary.copy(alpha = .22f * fade), radius = glow * p, center = ripple.center)
            drawCircle(
                colors.primary.copy(alpha = .8f * fade),
                radius = ring * p,
                center = ripple.center,
                style = Stroke(width = 3.dp.toPx() * fade),
            )
            for (spark in 0 until SPARKS) {
                val angle = spark * 2f * PI.toFloat() / SPARKS + .4f
                val distance = 8.dp.toPx() + (reach - 8.dp.toPx()) * p
                drawCircle(
                    colors.tertiary.copy(alpha = fade),
                    radius = 2.5.dp.toPx() * fade,
                    center = Offset(ripple.center.x + cos(angle) * distance, ripple.center.y + sin(angle) * distance),
                )
            }
        }
    }
}
