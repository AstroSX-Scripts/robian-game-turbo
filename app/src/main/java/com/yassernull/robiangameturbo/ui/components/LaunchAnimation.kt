package com.yassernull.robiangameturbo.ui.components

import android.content.Context
import android.content.ContextWrapper
import androidx.compose.animation.core.LinearEasing
import androidx.compose.animation.core.RepeatMode
import androidx.compose.animation.core.animateFloat
import androidx.compose.animation.core.infiniteRepeatable
import androidx.compose.animation.core.rememberInfiniteTransition
import androidx.compose.animation.core.tween
import androidx.compose.foundation.Canvas
import androidx.compose.material3.MaterialTheme
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.graphics.drawscope.rotate
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.unit.Dp
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.LifecycleEventObserver
import androidx.lifecycle.LifecycleOwner
import kotlin.math.PI
import kotlin.math.cos
import kotlin.math.sin

/**
 * The ring that circles the centered game while it starts: a turning arc, two
 * waves that spread out from the icon, and three dots that orbit it. [radius]
 * is the ring's distance from the center; [visibility] fades the whole ring.
 */
@Composable
internal fun launchRing(radius: Dp, visibility: () -> Float, modifier: Modifier = Modifier) {
    val colors = MaterialTheme.colorScheme
    val transition = rememberInfiniteTransition(label = "launchRing")
    val turn by transition.animateFloat(
        initialValue = 0f,
        targetValue = 360f,
        animationSpec = infiniteRepeatable(tween(1100, easing = LinearEasing), RepeatMode.Restart),
        label = "turn",
    )
    val wave by transition.animateFloat(
        initialValue = 0f,
        targetValue = 1f,
        animationSpec = infiniteRepeatable(tween(1600, easing = LinearEasing), RepeatMode.Restart),
        label = "wave",
    )
    Canvas(modifier) {
        val shown = visibility()
        if (shown <= 0f) return@Canvas
        val r = radius.toPx()
        val stroke = r * .06f
        // Waves: two rings half a cycle apart that grow and fade.
        for (step in 0..1) {
            val progress = (wave + step * .5f) % 1f
            drawCircle(
                color = colors.primary.copy(alpha = (1f - progress) * .45f * shown),
                radius = r * (1f + .45f * progress),
                center = center,
                style = Stroke(width = stroke * (1f - progress * .6f)),
            )
        }
        // Turning arc with a bright head and a fading tail.
        rotate(turn) {
            drawArc(
                brush = Brush.sweepGradient(
                    0f to Color.Transparent,
                    .75f to colors.primary.copy(alpha = shown),
                    1f to colors.tertiary.copy(alpha = shown),
                    center = center,
                ),
                startAngle = 0f,
                sweepAngle = 270f,
                useCenter = false,
                topLeft = Offset(center.x - r, center.y - r),
                size = Size(r * 2f, r * 2f),
                style = Stroke(width = stroke, cap = StrokeCap.Round),
            )
        }
        // Dots that orbit the other way.
        for (dot in 0..2) {
            val angle = ((-turn * .6f) + dot * 120f) * PI.toFloat() / 180f
            drawCircle(
                color = colors.tertiary.copy(alpha = .9f * shown),
                radius = stroke * .9f,
                center = Offset(center.x + cos(angle) * r * 1.12f, center.y + sin(angle) * r * 1.12f),
            )
        }
    }
}

/**
 * Runs [action] when the screen is no longer visible, such as when a game's window covers it. Also when the user
 * is back on it, as a game that crashes before its first frame never hides it. Without [returned] that does not
 * count: the app is still opening the game, and it was a question for a permission that went away.
 */
@Composable
internal fun onScreenLeft(returned: Boolean, action: () -> Unit) {
    val context = LocalContext.current
    val owner = remember(context) { context.lifecycleOwner() }
    val latest by rememberUpdatedState(action)
    val counts by rememberUpdatedState(returned)
    DisposableEffect(owner) {
        val observer = LifecycleEventObserver { _, event ->
            if (event == Lifecycle.Event.ON_STOP || (event == Lifecycle.Event.ON_RESUME && counts)) latest()
        }
        owner?.lifecycle?.addObserver(observer)
        onDispose { owner?.lifecycle?.removeObserver(observer) }
    }
}

private tailrec fun Context.lifecycleOwner(): LifecycleOwner? = when (this) {
    is LifecycleOwner -> this
    is ContextWrapper -> baseContext.lifecycleOwner()
    else -> null
}
