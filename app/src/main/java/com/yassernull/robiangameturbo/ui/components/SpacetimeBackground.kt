package com.yassernull.robiangameturbo.ui.components

import androidx.compose.animation.core.LinearEasing
import androidx.compose.animation.core.animateFloat
import androidx.compose.animation.core.infiniteRepeatable
import androidx.compose.animation.core.rememberInfiniteTransition
import androidx.compose.animation.core.tween
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.material3.MaterialTheme
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.remember
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.drawWithCache
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.isSpecified
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.graphics.layer.CompositingStrategy
import androidx.compose.ui.graphics.layer.drawLayer
import androidx.compose.ui.graphics.rememberGraphicsLayer
import androidx.compose.ui.unit.dp
import kotlin.math.PI
import kotlin.math.abs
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

// Farther than this from the center, in grid cells, the well bends a line by
// less than a pixel, so the line is drawn straight.
private const val BEND_REACH = 8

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
    val pen = remember { FabricPen() }
    // The fabric is drawn once into this picture. The screen and every blurred button show the picture.
    val picture = rememberGraphicsLayer()
    picture.compositingStrategy = CompositingStrategy.Offscreen
    Spacer(
        modifier.fillMaxSize().drawWithCache {
            val center = focus()
            val pull = gravity().coerceIn(0f, 1.5f)
            // The grid slides one cell sideways per game in the carousel, and drifts toward the viewer.
            val pages = scroll()
            val slideX = pages - floor(pages)
            val drift = (time * 8f) - floor(time * 8f)
            pen.aim(
                cx = if (center.isSpecified) center.x else size.width / 2f,
                cy = if (center.isSpecified) center.y else size.height / 2f,
                focal = size.height * 1.1f,
                yaw = sin(time * 2f * PI.toFloat()) * SWAY_DEGREES * PI.toFloat() / 180f,
                well = pull * WELL_DEPTH,
            )
            picture.record {
                drawRect(base)
                // A soft light at the bottom of the well, under the grid.
                if (pull > 0f) {
                    val bottom = pen.wellLight()
                    val reach = size.height * 1.1f * WELL_RADIUS * 1.6f / (CAMERA_DISTANCE * 1.1f)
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
                val stroke = Stroke(width = 1.dp.toPx())
                val color = lineColor.copy(alpha = .5f)
                // Lines that run across, one per row of cells.
                for (row in NEAR_EDGE..FAR_EDGE) drawPath(pen.across(row - drift), color, style = stroke)
                // Lines that run ahead, toward the horizon.
                for (column in -HALF_WIDTH..HALF_WIDTH) drawPath(pen.ahead(column - slideX), color, style = stroke)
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
            onDrawBehind { drawLayer(picture) }
        },
    )
}

/** Turns the fabric's lines into paths on the screen, with points only where a line bends. */
private class FabricPen {
    private val path = Path()
    private val cameraRange = hypot(CAMERA_HEIGHT, CAMERA_DISTANCE)
    private val sinPitch = CAMERA_HEIGHT / cameraRange
    private val cosPitch = CAMERA_DISTANCE / cameraRange
    private var cx = 0f
    private var cy = 0f
    private var focal = 0f
    private var sinYaw = 0f
    private var cosYaw = 1f
    private var well = 0f

    // The line's last point as the camera sees it.
    private var started = false
    private var lastRight = 0f
    private var lastUp = 0f
    private var lastDepth = 0f

    fun aim(cx: Float, cy: Float, focal: Float, yaw: Float, well: Float) {
        this.cx = cx
        this.cy = cy
        this.focal = focal
        this.well = well
        sinYaw = sin(yaw)
        cosYaw = cos(yaw)
    }

    /** The line across the fabric [z] cells ahead of the center. The path is reused by the next line. */
    fun across(z: Float): Path {
        begin()
        lineTo(-HALF_WIDTH.toFloat(), z)
        if (well > 0f && abs(z) < BEND_REACH) {
            for (i in -BEND_REACH * SAMPLES_PER_CELL..BEND_REACH * SAMPLES_PER_CELL) lineTo(i.toFloat() / SAMPLES_PER_CELL, z)
        }
        lineTo(HALF_WIDTH.toFloat(), z)
        return path
    }

    /** The line toward the horizon [x] cells right of the center. The path is reused by the next line. */
    fun ahead(x: Float): Path {
        begin()
        lineTo(x, NEAR_EDGE.toFloat())
        if (well > 0f && abs(x) < BEND_REACH) {
            for (i in NEAR_EDGE * SAMPLES_PER_CELL + 1..BEND_REACH * SAMPLES_PER_CELL) lineTo(x, i.toFloat() / SAMPLES_PER_CELL)
        }
        lineTo(x, FAR_EDGE.toFloat())
        return path
    }

    /** Where the light at the bottom of the well is on the screen. */
    fun wellLight(): Offset {
        val y = -well * .6f - CAMERA_HEIGHT
        val depth = CAMERA_DISTANCE * cosPitch - y * sinPitch
        return Offset(cx, cy - focal * (y * cosPitch + CAMERA_DISTANCE * sinPitch) / depth)
    }

    private fun begin() {
        path.reset()
        started = false
    }

    // Goes on to a point of the fabric, x across and z ahead. A part behind the camera is cut off.
    private fun lineTo(x: Float, z: Float) {
        // How far the fabric sinks here, pulled down by the selected game.
        val r = (x * x + z * z) / (WELL_RADIUS * WELL_RADIUS)
        val y = -well / (1f + r * r) - CAMERA_HEIGHT
        val right = x * cosYaw - z * sinYaw
        val away = x * sinYaw + z * cosYaw + CAMERA_DISTANCE
        val depth = away * cosPitch - y * sinPitch
        val up = y * cosPitch + away * sinPitch
        val visible = depth >= NEAR_PLANE
        if (!started) {
            if (visible) path.moveTo(cx + focal * right / depth, cy - focal * up / depth)
        } else {
            val wasVisible = lastDepth >= NEAR_PLANE
            if (visible != wasVisible) {
                val part = (NEAR_PLANE - lastDepth) / (depth - lastDepth)
                val cutX = cx + focal * (lastRight + (right - lastRight) * part) / NEAR_PLANE
                val cutY = cy - focal * (lastUp + (up - lastUp) * part) / NEAR_PLANE
                if (visible) path.moveTo(cutX, cutY) else path.lineTo(cutX, cutY)
            }
            if (visible) path.lineTo(cx + focal * right / depth, cy - focal * up / depth)
        }
        started = true
        lastRight = right
        lastUp = up
        lastDepth = depth
    }
}
