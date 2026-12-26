/*
* Provides the Compose theme and color scheme.
*/
package com.yassernull.robiangameturbo.ui.theme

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
import androidx.compose.ui.graphics.lerp
import androidx.compose.ui.graphics.luminance
import androidx.compose.ui.platform.LocalContext
import androidx.core.view.WindowInsetsControllerCompat
import com.yassernull.robiangameturbo.core.preferences.Preferences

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

    fun mode(context: Context): String = current.value ?: Preferences.getTheme(context).also { current.value = it }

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
fun robianGameTurboTheme(content: @Composable () -> Unit) {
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

/**
 * Theme of the in-game menu. [mode] is one of [ThemeSetting]'s for a menu with a
 * look of its own, null to follow the app. [primary] is its main color, 0 for the phone's.
 */
@Composable
fun menuTheme(mode: String?, primary: Int, content: @Composable () -> Unit) {
    if (mode == null) return robianGameTurboTheme(content)
    val context = LocalContext.current
    val dark = mode != ThemeSetting.LIGHT
    val base = when {
        Build.VERSION.SDK_INT >= Build.VERSION_CODES.S && primary == 0 -> if (dark) dynamicDarkColorScheme(context) else dynamicLightColorScheme(context)
        dark -> DarkColorScheme
        else -> LightColorScheme
    }
    val colored = if (primary == 0) base else base.withPrimary(Color(primary), dark)
    MaterialTheme(colorScheme = if (mode == ThemeSetting.BLACK) colored.black() else colored, typography = Typography, content = content)
}

/** The scheme built around [color], moved toward white or black until it stands out from the background. */
private fun ColorScheme.withPrimary(color: Color, dark: Boolean): ColorScheme {
    var main = color
    repeat(12) { if (if (dark) main.luminance() < .2f else main.luminance() > .3f) main = lerp(main, if (dark) Color.White else Color.Black, .15f) }
    val back = if (dark) Color(0xFF141218) else Color(0xFFFDFBFF)
    val container = lerp(back, main, if (dark) .32f else .22f)
    val onContainer = lerp(main, if (dark) Color.White else Color.Black, .7f)
    val onMain = if (main.luminance() > .18f) Color.Black else Color.White
    return copy(
        primary = main,
        onPrimary = onMain,
        primaryContainer = container,
        onPrimaryContainer = onContainer,
        secondary = main,
        onSecondary = onMain,
        secondaryContainer = container,
        onSecondaryContainer = onContainer,
        tertiary = main,
        onTertiary = onMain,
        surfaceTint = main,
        background = lerp(back, main, .03f),
        surface = lerp(back, main, .03f),
        surfaceContainerHigh = lerp(back, main, .1f),
        surfaceContainerHighest = lerp(back, main, .14f),
    )
}
