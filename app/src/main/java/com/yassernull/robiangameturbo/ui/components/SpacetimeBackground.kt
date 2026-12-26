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
import kotlin.math.atan2
import kotlin.math.cos
import kotlin.math.floor
import kotlin.math.hypot
import kotlin.math.sin

// One full loop of the background's slow motion, in milliseconds.
private const val LOOP_MS = 32_000

// The fabric, in grid cells: how far it reaches to each side, behind the
// camera and ahead of it. The far edge is lost in the fog.
private const val HALF_WIDTH = 30
private const val NEAR_EDGE = -6
private const val FAR_EDGE = 24

// Points per grid cell along each line, so lines can bend smoothly.
private const val SAMPLES_PER_CELL = 4

// The camera sits above and behind the center of the fabric, looking down at
// it; the center lands in the middle of the screen, under the selected game.
private const val CAMERA_HEIGHT = 3.4f
private const val CAMERA_DISTANCE = 6.5f
private const val NEAR_PLANE = .35f

// Gentle turn of the fabric around its center, in degrees.
private const val SWAY_DEGREES = 7f

// The gravity well under the selected game: how deep it sinks and how wide
// its mouth is, in grid cells.
private const val WELL_DEPTH = 2.2f
private const val WELL_RADIUS = 1.5f

/**
 * The home screen's background: a spacetime fabric, a grid drawn in 3D
 * perspective that reaches out in every direction and fades into the
 * distance. It turns slowly and drifts toward the viewer, and it slides
 * sideways with the carousel ([scroll], in pages). Drawn in code from the
 * theme: the background color behind lines in the text color.
 *
 * The fabric's center sits under [focus], the middle of the selected game's
 * icon in this background's coordinates (the screen's middle when unknown).
 * There the fabric sinks into a gravity well, as deep as [gravity] says:
 * 0 is flat, 1 is a full well.
 *
 * The camera also circles the selected game as the phone moves, as [tilt]
 * says, in radians: x takes it around the game to either side and y higher
 * or lower over it, always looking at the game, so the game stays in place
 * while the fabric turns around it.
 */
@Composable
fun spacetimeBackground(
    modifier: Modifier = Modifier,
    scroll: () -> Float = { 0f },
    focus: () -> Offset = { Offset.Unspecified },
    gravity: () -> Float = { 0f },
    tilt: () -> Offset = { Offset.Zero },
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
        // The camera circles the center: higher or lower over it, still looking at it.
        val turn = tilt()
        val pitch = atan2(CAMERA_HEIGHT, CAMERA_DISTANCE) + turn.y
        val cameraRange = hypot(CAMERA_HEIGHT, CAMERA_DISTANCE)
        val cameraHeight = cameraRange * sin(pitch)
        val cameraDistance = cameraRange * cos(pitch)
        val sinPitch = sin(pitch)
        val cosPitch = cos(pitch)
        val yaw = sin(time * 2f * PI.toFloat()) * SWAY_DEGREES * PI.toFloat() / 180f + turn.x
        val sinYaw = sin(yaw)
        val cosYaw = cos(yaw)
        // The grid slides one cell sideways per game in the carousel, and drifts toward the viewer.
        val pages = scroll()
        val slideX = pages - floor(pages)
        val drift = (time * 8f) - floor(time * 8f)
        val stroke = Stroke(width = 1.dp.toPx())

        // Projects a point of the fabric (x across, z ahead, y up) to the screen,
        // or returns null when it is behind the camera.
        fun project(x: Float, z: Float, y: Float): Offset? {
            val rx = x * cosYaw - z * sinYaw
            val rz = x * sinYaw + z * cosYaw
            val py = y - cameraHeight
            val pz = rz + cameraDistance
            val depth = pz * cosPitch - py * sinPitch
            if (depth < NEAR_PLANE) return null
            val up = py * cosPitch + pz * sinPitch
            return Offset(cx + focal * rx / depth, cy - focal * up / depth)
        }

        // How far the fabric sinks at a point, pulled down by the selected game.
        fun sink(x: Float, z: Float): Float {
            val r = (x * x + z * z) / (WELL_RADIUS * WELL_RADIUS)
            return -well / (1f + r * r)
        }

        fun strokeLine(points: Int, point: (Int) -> Offset?) {
            path.reset()
            var open = false
            for (i in 0 until points) {
                val p = point(i)
                if (p == null) {
                    open = false
                } else if (!open) {
                    path.moveTo(p.x, p.y)
                    open = true
                } else {
                    path.lineTo(p.x, p.y)
                }
            }
            drawPath(path, lineColor.copy(alpha = .5f), style = stroke)
        }

        // A soft light at the bottom of the well, under the grid.
        if (pull > 0f) {
            project(0f, 0f, -well * .6f)?.let { bottom ->
                val reach = focal * WELL_RADIUS * 1.6f / (CAMERA_DISTANCE * 1.1f)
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
        for (row in NEAR_EDGE..FAR_EDGE) {
            val z = row - drift
            strokeLine(acrossPoints) { i ->
                val x = -HALF_WIDTH + i * step
                project(x, z, sink(x, z))
            }
        }
        // Lines that run ahead, toward the horizon.
        val aheadPoints = (FAR_EDGE - NEAR_EDGE) * SAMPLES_PER_CELL + 1
        for (column in -HALF_WIDTH..HALF_WIDTH) {
            val x = column - slideX
            strokeLine(aheadPoints) { i ->
                val z = NEAR_EDGE + i * step
                project(x, z, sink(x, z))
            }
        }

        // Fog: the far part of the fabric fades into the background.
        drawRect(
            Brush.verticalGradient(
                0f to base,
                .3f to base.copy(alpha = .7f),
                1f to base.copy(alpha = 0f),
                startY = 0f,
                endY = size.height * .55f,
            ),
        )
        // The near edge darkens a little too, so the fabric seems to float.
        drawRect(
            Brush.verticalGradient(
                0f to base.copy(alpha = 0f),
                1f to base.copy(alpha = .6f),
                startY = size.height * .75f,
                endY = size.height,
            ),
        )
    }
}
