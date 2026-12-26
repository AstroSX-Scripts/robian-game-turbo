package com.yassernull.robiangameturbo.ui.components

import android.content.Context
import android.hardware.Sensor
import android.hardware.SensorEvent
import android.hardware.SensorEventListener
import android.hardware.SensorManager
import android.view.Surface
import android.view.WindowManager
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.State
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.platform.LocalConfiguration
import androidx.compose.ui.platform.LocalContext
import kotlin.math.exp

// The furthest the scene circles with the phone, in radians: about 26 degrees
// around the game to either side and 11 degrees higher or lower over it.
private const val MAX_TURN = .45f
private const val MAX_TIP = .2f

// How fast the scene drifts back to rest once the phone is held still, in seconds.
private const val SETTLE_SECONDS = 1.6f

/**
 * How the phone has just been turned, from its gyroscope: x is a turn to the
 * side (turning it left or right, or like a steering wheel) and y a tip
 * forward or back, both in radians and relative to the screen as it is shown. The values follow the
 * phone's motion and drift back to zero when it is held still, so the scene
 * always comes back to rest. Stays at zero on a phone without a gyroscope.
 */
@Composable
fun rememberDeviceTilt(): State<Offset> {
    val context = LocalContext.current
    val tilt = remember { mutableStateOf(Offset.Zero) }
    val orientation = LocalConfiguration.current.orientation
    DisposableEffect(context, orientation) {
        val sensors = context.getSystemService(Context.SENSOR_SERVICE) as? SensorManager
        val gyroscope = sensors?.getDefaultSensor(Sensor.TYPE_GYROSCOPE)

        @Suppress("DEPRECATION")
        val rotation = (context.getSystemService(Context.WINDOW_SERVICE) as? WindowManager)?.defaultDisplay?.rotation ?: Surface.ROTATION_0
        var last = 0L
        val listener = object : SensorEventListener {
            override fun onSensorChanged(event: SensorEvent) {
                val previous = last
                last = event.timestamp
                if (previous == 0L) return
                val seconds = ((event.timestamp - previous) / 1e9f).coerceIn(0f, .1f)
                // Turn the phone's axes into the screen's, as it is rotated now.
                val aroundScreen = event.values[2]
                val (aroundX, aroundY) = when (rotation) {
                    Surface.ROTATION_90 -> -event.values[1] to event.values[0]
                    Surface.ROTATION_180 -> -event.values[0] to -event.values[1]
                    Surface.ROTATION_270 -> event.values[1] to -event.values[0]
                    else -> event.values[0] to event.values[1]
                }
                val settle = exp(-seconds / SETTLE_SECONDS)
                val current = tilt.value
                tilt.value = Offset(
                    ((current.x + (aroundY - aroundScreen) * seconds) * settle).coerceIn(-MAX_TURN, MAX_TURN),
                    ((current.y + aroundX * seconds) * settle).coerceIn(-MAX_TIP, MAX_TIP),
                )
            }

            override fun onAccuracyChanged(sensor: Sensor?, accuracy: Int) = Unit
        }
        if (sensors != null && gyroscope != null) sensors.registerListener(listener, gyroscope, SensorManager.SENSOR_DELAY_GAME)
        onDispose {
            sensors?.unregisterListener(listener)
            tilt.value = Offset.Zero
        }
    }
    return tilt
}
