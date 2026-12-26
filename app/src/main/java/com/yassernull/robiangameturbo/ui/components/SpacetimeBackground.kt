package com.yassernull.robiangameturbo.ui.components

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
import androidx.compose.runtime.remember
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.isSpecified
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.unit.dp
import kotlin.math.PI
import kotlin.math.cos
import kotlin.math.floor
import kotlin.math.sin

// One full loop of the background's slow motion, in milliseconds.
private const val LOOP_MS = 32_000

// The fabric, in grid cells, around its center: how far it reaches to each
// side and up and down. Enough to fill a landscape screen while it turns.
private const val HALF_WIDTH = 14
private const val HALF_DEPTH = 10

// Points per grid cell along each line, so lines can bend smoothly.
private const val SAMPLES_PER_CELL = 4

// The camera sits straight above the center of the fabric, looking down at
// it, this many cells away; the center lands under the selected game.
private const val CAMERA_HEIGHT = 7.3f

// Gentle turn of the fabric around its center, in degrees.
private const val SWAY_DEGREES = 7f

// The gravity well under the selected game: how deep it sinks and how wide
// its mouth is, in grid cells.
private const val WELL_DEPTH = 2.2f
private const val WELL_RADIUS = 1.5f

/**
 * The home screen's background: a spacetime fabric, a grid seen from straight
 * above that fades out toward the screen's edges. It turns slowly and drifts,
 * and it slides sideways with the carousel ([scroll], in pages). Drawn in code
 * from the theme: the background color behind lines in the text color.
 *
 * The fabric's center sits under [focus], the middle of the selected game's
 * icon in this background's coordinates (the screen's middle when unknown).
 * There the fabric sinks into a gravity well, as deep as [gravity] says:
 * 0 is flat, 1 is a full well. Seen from above, the well draws the lines in
 * toward the game.
 */
@Composable
fun spacetimeBackground(
    modifier: Modifier = Modifier,
    scroll: () -> Float = { 0f },
    focus: () -> Offset = { Offset.Unspecified },
    gravity: () -> Float = { 0f },
) {
    val colors = MaterialTheme.colorScheme
    val base = colors.background
    val lineColor = colors.onBackground
    val glow = colors.primary
    val transition = rememberInfiniteTransition(label = "spacetime")
    val time by transition.animateFloat(
        initialValue = 0f,
        targetValue = 1f,
        animationSpec = infiniteRepeatable(tween(LOOP_MS, easing = LinearEasing)),
        label = "spacetimeTime",
    )
    val path = remember { Path() }
    Canvas(modifier.fillMaxSize()) {
        drawRect(base)
        val focal = size.height * 1.1f
        val center = focus()
        val cx = if (center.isSpecified) center.x else size.width / 2f
        val cy = if (center.isSpecified) center.y else size.height / 2f
        val pull = gravity().coerceIn(0f, 1.5f)
        val well = pull * WELL_DEPTH
        val yaw = sin(time * 2f * PI.toFloat()) * SWAY_DEGREES * PI.toFloat() / 180f
        val sinYaw = sin(yaw)
        val cosYaw = cos(yaw)
        // The grid slides one cell sideways per game in the carousel, and drifts slowly.
        val pages = scroll()
        val slideX = pages - floor(pages)
        val drift = (time * 8f) - floor(time * 8f)
        val stroke = Stroke(width = 1.dp.toPx())

        // Projects a point of the fabric (x across, z up the screen, y toward the
        // camera) to the screen. A point that sinks is farther, so it draws nearer
        // the center.
        fun project(x: Float, z: Float, y: Float): Offset {
            val rx = x * cosYaw - z * sinYaw
            val rz = x * sinYaw + z * cosYaw
            val depth = CAMERA_HEIGHT - y
            return Offset(cx + focal * rx / depth, cy - focal * rz / depth)
        }

        // How far the fabric sinks at a point, pulled down by the selected game.
        fun sink(x: Float, z: Float): Float {
            val r = (x * x + z * z) / (WELL_RADIUS * WELL_RADIUS)
            return -well / (1f + r * r)
        }

        fun strokeLine(points: Int, point: (Int) -> Offset) {
            path.reset()
            val first = point(0)
            path.moveTo(first.x, first.y)
            for (i in 1 until points) {
                val p = point(i)
                path.lineTo(p.x, p.y)
            }
            drawPath(path, lineColor.copy(alpha = .5f), style = stroke)
        }

        // A soft light at the bottom of the well, under the grid.
        if (pull > 0f) {
            project(0f, 0f, -well * .6f).let { bottom ->
                val reach = focal * WELL_RADIUS * 1.6f / CAMERA_HEIGHT
                drawCircle(
                    Brush.radialGradient(
                        listOf(glow.copy(alpha = .3f * pull.coerceAtMost(1f)), Color.Transparent),
                        center = bottom,
                        radius = reach,
                    ),
                    radius = reach,
                    center = bottom,
                )
            }
        }

        val step = 1f / SAMPLES_PER_CELL
        // Lines that run across, one per row of cells.
        val acrossPoints = HALF_WIDTH * 2 * SAMPLES_PER_CELL + 1
        for (row in -HALF_DEPTH..HALF_DEPTH) {
            val z = row - drift
            strokeLine(acrossPoints) { i ->
                val x = -HALF_WIDTH + i * step
                project(x, z, sink(x, z))
            }
        }
        // Lines that run up and down, one per column of cells.
        val upPoints = HALF_DEPTH * 2 * SAMPLES_PER_CELL + 1
        for (column in -HALF_WIDTH..HALF_WIDTH) {
            val x = column - slideX
            strokeLine(upPoints) { i ->
                val z = -HALF_DEPTH + i * step
                project(x, z, sink(x, z))
            }
        }

        // The fabric fades into the background toward the screen's edges.
        drawRect(
            Brush.radialGradient(
                0f to base.copy(alpha = 0f),
                .55f to base.copy(alpha = .15f),
                1f to base.copy(alpha = .8f),
                center = Offset(cx, cy),
                radius = maxOf(size.width, size.height) * .6f,
            ),
        )
    }
}
