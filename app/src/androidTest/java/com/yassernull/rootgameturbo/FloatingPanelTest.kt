package com.yassernull.rootgameturbo

import android.content.res.Configuration
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.size
import androidx.compose.material3.Text
import androidx.compose.ui.Modifier
import androidx.compose.ui.test.assertIsDisplayed
import androidx.compose.ui.test.isDisplayed
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.compose.ui.test.onNodeWithContentDescription
import androidx.compose.ui.test.onNodeWithTag
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.performClick
import androidx.compose.ui.test.performTouchInput
import androidx.compose.ui.test.swipeUp
import androidx.compose.ui.unit.dp
import androidx.test.platform.app.InstrumentationRegistry
import com.yassernull.rootgameturbo.ui.components.floatingFpsText
import com.yassernull.rootgameturbo.ui.components.floatingPanel
import java.util.Locale
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test

class FloatingPanelTest {
    @get:Rule val compose = createComposeRule()

    @Test
    fun hideButtonRemainsVisibleWhenSettingsScroll() {
        val context = InstrumentationRegistry.getInstrumentation().targetContext
        var hidden = false
        compose.setContent {
            Box(Modifier.size(280.dp, 240.dp)) {
                floatingPanel(blurred = true, onHide = { hidden = true }) {
                    repeat(20) { Text("Setting $it", modifier = Modifier.height(48.dp)) }
                }
            }
        }
        val hide = compose.onNodeWithContentDescription(context.getString(R.string.floating_hide))
        hide.assertIsDisplayed()
        compose.onNodeWithText("Setting 0").assertIsDisplayed()
        compose.onNodeWithTag("floating_panel_settings").performTouchInput { swipeUp() }
        assertTrue(!compose.onNodeWithText("Setting 0").isDisplayed())
        hide.assertIsDisplayed().performClick()
        compose.runOnIdle { assertTrue(hidden) }
    }

    @Test
    fun counterShowsOriginalGeneratedAndDisplayedOnSeparateLines() {
        val context = InstrumentationRegistry.getInstrumentation().targetContext
        val english = context.createConfigurationContext(Configuration(context.resources.configuration).apply { setLocale(Locale.US) })
        assertEquals("Fps: 30\nGenerated Fps: 27\nDisplayed Fps: 56", floatingFpsText(english, 30, 27, 56))
        assertEquals("Fps: 30\nGenerated Fps: 0\nDisplayed Fps: —", floatingFpsText(english, 30, 0, -1))
    }
}
