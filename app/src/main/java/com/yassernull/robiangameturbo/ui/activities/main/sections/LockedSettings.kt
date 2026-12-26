package com.yassernull.robiangameturbo.ui.activities.main.sections

import androidx.compose.animation.core.animateFloatAsState
import androidx.compose.foundation.gestures.detectTapGestures
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.remember
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.drawWithContent
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Rect
import androidx.compose.ui.graphics.ColorFilter
import androidx.compose.ui.graphics.ColorMatrix
import androidx.compose.ui.graphics.Paint
import androidx.compose.ui.graphics.drawscope.drawIntoCanvas
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.input.pointer.pointerInput

/**
 * Shows [content] grayed out and untouchable while [locked]. Taps are caught
 * by a layer on top; swipes pass through, so the page still scrolls.
 */
@Composable
internal fun lockedSettings(locked: Boolean, content: @Composable ColumnScope.() -> Unit) {
    val dim by animateFloatAsState(if (locked) 1f else 0f, label = "lockedSettings")
    val gray = remember { Paint().apply { colorFilter = ColorFilter.colorMatrix(ColorMatrix().apply { setToSaturation(0f) }) } }
    Box {
        Column(
            Modifier
                .graphicsLayer { alpha = 1f - .5f * dim }
                .drawWithContent {
                    if (dim > 0f) {
                        drawIntoCanvas { canvas ->
                            canvas.saveLayer(Rect(Offset.Zero, size), gray)
                            drawContent()
                            canvas.restore()
                        }
                    } else {
                        drawContent()
                    }
                },
            content = content,
        )
        if (locked) Box(Modifier.matchParentSize().pointerInput(Unit) { detectTapGestures { } })
    }
}
