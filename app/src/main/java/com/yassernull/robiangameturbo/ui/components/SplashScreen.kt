package com.yassernull.robiangameturbo.ui.components

import androidx.compose.animation.core.Animatable
import androidx.compose.animation.core.FastOutSlowInEasing
import androidx.compose.animation.core.tween
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.unit.dp
import androidx.core.graphics.drawable.toBitmap
import com.yassernull.robiangameturbo.R
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch

/**
 * The splash screen: the app icon fades in on pure black (#000000), then the
 * app comes in, fading in and growing into place. It plays once when the app
 * opens, not when the screen is rebuilt (after a language change, for example).
 * [content] is told when the app has fully come in (true from the start when
 * the splash already played).
 */
@Composable
fun appEntrance(content: @Composable (entered: Boolean) -> Unit) {
    var played by rememberSaveable { mutableStateOf(false) }
    val iconAlpha = remember { Animatable(0f) }
    val enter = remember { Animatable(if (played) 1f else 0f) }
    LaunchedEffect(Unit) {
        if (played) return@LaunchedEffect
        iconAlpha.animateTo(1f, tween(700, easing = FastOutSlowInEasing))
        delay(350)
        launch { iconAlpha.animateTo(0f, tween(400)) }
        enter.animateTo(1f, tween(650, easing = FastOutSlowInEasing))
        played = true
    }
    Box(Modifier.fillMaxSize().background(Color.Black)) {
        // The app is built behind the splash, so it is ready when it comes in.
        Box(
            Modifier.fillMaxSize().graphicsLayer {
                alpha = enter.value
                val scale = .9f + .1f * enter.value
                scaleX = scale
                scaleY = scale
            },
        ) { content(played) }
        if (!played) {
            val context = LocalContext.current
            val icon = remember(context) {
                context.getDrawable(R.mipmap.ic_launcher)?.toBitmap(288, 288)?.asImageBitmap()
            }
            icon?.let {
                Image(
                    bitmap = it,
                    contentDescription = null,
                    modifier = Modifier
                        .align(Alignment.Center)
                        .size(112.dp)
                        .graphicsLayer { alpha = iconAlpha.value }
                        .clip(CircleShape),
                )
            }
        }
    }
}
