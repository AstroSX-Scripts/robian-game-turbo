package com.yassernull.nullgameturbo.ui.home

import androidx.compose.animation.core.LinearEasing
import androidx.compose.animation.core.animateFloat
import androidx.compose.animation.core.infiniteRepeatable
import androidx.compose.animation.core.rememberInfiniteTransition
import androidx.compose.animation.core.tween
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.material3.MaterialTheme
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.drawscope.DrawScope
import androidx.compose.ui.unit.dp
import kotlin.math.PI
import kotlin.math.cos
import kotlin.math.floor
import kotlin.math.sin

// One full loop of the background, in milliseconds. Every motion below uses a
// whole number of turns per loop, so the end of a loop matches its start.
private const val LOOP_MS = 24_000
private const val SPARK_COUNT = 28

/**
 * The home screen's moving background, drawn in code from the theme colors:
 * three soft glows that drift around the screen, faint diagonal light lines
 * that slide sideways, and small sparks that rise and fade. [scroll] is the
 * carousel position in pages; the glows and lines drift with it for depth.
 */
@Composable
fun animatedBackground(modifier: Modifier = Modifier, scroll: () -> Float = { 0f }) {
    val colors = MaterialTheme.colorScheme
    val base = colors.background
    val glowA = colors.primary
    val glowB = colors.tertiary
    val glowC = colors.secondary
    val lineColor = colors.onBackground.copy(alpha = .05f)
    val transition = rememberInfiniteTransition(label = "homeBackground")
    val time by transition.animateFloat(
        initialValue = 0f,
        targetValue = 1f,
        animationSpec = infiniteRepeatable(tween(LOOP_MS, easing = LinearEasing)),
        label = "homeBackgroundTime",
    )
    Canvas(modifier.fillMaxSize()) {
        drawRect(base)
        val turn = time * 2f * PI.toFloat()
        val reach = size.maxDimension
        val pages = scroll()
        // Bounded sway, so a carousel that has looped far still keeps the glows on screen.
        val sway = sin(pages * .7f) * size.width * .08f
        glow(glowA, Offset(size.width * (.5f + .35f * sin(turn)) - sway, size.height * (.3f + .2f * cos(turn * 2f))), reach * .55f, .32f)
        glow(glowB, Offset(size.width * (.5f + .4f * cos(turn + 1f)) + sway * .6f, size.height * (.72f + .15f * sin(turn * 3f + 2f))), reach * .5f, .26f)
        glow(glowC, Offset(size.width * (.5f + .3f * sin(turn * 2f + 4f)) - sway * 1.4f, size.height * (.5f + .3f * cos(turn + 3f))), reach * .4f, .2f)

        val spacing = 56.dp.toPx()
        val stroke = 1.dp.toPx()
        val drift = time * spacing * 6f - pages * spacing * .5f
        var x = -size.height + (drift % spacing + spacing) % spacing
        while (x < size.width) {
            drawLine(lineColor, Offset(x, size.height), Offset(x + size.height, 0f), stroke)
            x += spacing
        }

        repeat(SPARK_COUNT) { i ->
            val seedX = fract(sin(i * 12.9898f) * 43758.547f)
            val seedY = fract(sin(i * 78.233f) * 12345.679f)
            val phase = fract(time * (1 + i % 3) + seedY)
            val fade = sin(phase * PI.toFloat())
            drawCircle(
                color = glowA.copy(alpha = .45f * fade),
                radius = (1.5f + 2f * seedX).dp.toPx(),
                center = Offset(seedX * size.width, size.height * (1f - phase)),
            )
        }
    }
}

private fun DrawScope.glow(color: Color, center: Offset, radius: Float, alpha: Float) {
    drawCircle(
        brush = Brush.radialGradient(listOf(color.copy(alpha = alpha), Color.Transparent), center = center, radius = radius),
        radius = radius,
        center = center,
    )
}

private fun fract(value: Float): Float = value - floor(value)
