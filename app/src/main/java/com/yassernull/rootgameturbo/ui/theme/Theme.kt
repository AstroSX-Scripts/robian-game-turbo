/*
* Provides the Compose theme and color scheme.
*/
package com.yassernull.rootgameturbo.ui.theme

import android.app.Activity
import android.content.Context
import android.os.Build
import androidx.compose.foundation.isSystemInDarkTheme
import androidx.compose.material3.ColorScheme
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.darkColorScheme
import androidx.compose.material3.dynamicDarkColorScheme
import androidx.compose.material3.dynamicLightColorScheme
import androidx.compose.material3.lightColorScheme
import androidx.compose.runtime.Composable
import androidx.compose.runtime.SideEffect
import androidx.compose.runtime.mutableStateOf
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.platform.LocalContext
import androidx.core.view.WindowInsetsControllerCompat
import com.yassernull.rootgameturbo.core.Preferences

private val DarkColorScheme =
    darkColorScheme(
        primary = Purple80,
        secondary = PurpleGrey80,
        tertiary = Pink80,
    )

private val LightColorScheme =
    lightColorScheme(
        primary = Purple40,
        secondary = PurpleGrey40,
        tertiary = Pink40,
    )

/** The app theme the user picked in settings: follow the system, light, dark or black. */
object ThemeSetting {
    const val SYSTEM = "system"
    const val LIGHT = "light"
    const val DARK = "dark"
    const val BLACK = "black"
    val modes = listOf(SYSTEM, LIGHT, DARK, BLACK)

    // Shared by every screen and the in-game floating menu, so a change shows at once.
    private val current = mutableStateOf<String?>(null)

    fun mode(context: Context): String =
        current.value ?: Preferences.getTheme(context).also { current.value = it }

    fun set(context: Context, mode: String) {
        val value = mode.takeIf { it in modes } ?: SYSTEM
        Preferences.saveTheme(context, value)
        current.value = value
    }
}

/** Dark scheme with true black backgrounds, for OLED screens. */
private fun ColorScheme.black(): ColorScheme = copy(
    background = Color.Black,
    surface = Color.Black,
    surfaceDim = Color.Black,
    surfaceContainerLowest = Color.Black,
    surfaceContainerLow = Color(0xFF0B0B0B),
    surfaceContainer = Color(0xFF121212),
    surfaceContainerHigh = Color(0xFF1A1A1A),
    surfaceContainerHighest = Color(0xFF222222),
)

@Composable
fun rootGameTurboTheme(content: @Composable () -> Unit) {
    val context = LocalContext.current
    val mode = ThemeSetting.mode(context)
    val dark = when (mode) {
        ThemeSetting.LIGHT -> false
        ThemeSetting.DARK, ThemeSetting.BLACK -> true
        else -> isSystemInDarkTheme()
    }
    val dynamic = Build.VERSION.SDK_INT >= Build.VERSION_CODES.S
    val base = when {
        dynamic && dark -> dynamicDarkColorScheme(context)
        dynamic -> dynamicLightColorScheme(context)
        dark -> DarkColorScheme
        else -> LightColorScheme
    }
    val colorScheme = if (mode == ThemeSetting.BLACK) base.black() else base

    (context as? Activity)?.window?.let { window ->
        SideEffect {
            WindowInsetsControllerCompat(window, window.decorView).apply {
                isAppearanceLightStatusBars = !dark
                isAppearanceLightNavigationBars = !dark
            }
        }
    }

    MaterialTheme(
        colorScheme = colorScheme,
        typography = Typography,
        content = content,
    )
}
