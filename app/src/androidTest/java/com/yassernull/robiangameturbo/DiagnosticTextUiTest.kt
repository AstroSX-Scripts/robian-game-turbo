package com.yassernull.robiangameturbo

import androidx.compose.material3.MaterialTheme
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.test.assertIsDisplayed
import androidx.compose.ui.test.hasScrollToIndexAction
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.compose.ui.test.onAllNodesWithText
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.performClick
import androidx.compose.ui.test.performScrollToIndex
import androidx.test.platform.app.InstrumentationRegistry
import com.yassernull.robiangameturbo.ui.components.diagnosticChunks
import com.yassernull.robiangameturbo.ui.components.virtualCrashDialog
import org.junit.Rule
import org.junit.Test

class DiagnosticTextUiTest {
    @get:Rule val compose = createComposeRule()

    @Test
    fun largeSingleLineReportCanRenderScrollAndClose() {
        val report = "BEGIN-REPORT " + "x".repeat(2 * 1024 * 1024) + " END-REPORT"
        compose.setContent {
            MaterialTheme {
                var open by remember { mutableStateOf(true) }
                if (open) {
                    virtualCrashDialog(report, {}, {}, { open = false })
                }
            }
        }
        compose.waitUntil(10_000) {
            compose.onAllNodesWithText("BEGIN-REPORT", substring = true).fetchSemanticsNodes().isNotEmpty()
        }
        compose.onNodeWithText("BEGIN-REPORT", substring = true).assertIsDisplayed()
        compose.onNode(hasScrollToIndexAction()).performScrollToIndex(diagnosticChunks(report).lastIndex)
        compose.onNodeWithText("END-REPORT", substring = true).assertIsDisplayed()
        val close = InstrumentationRegistry.getInstrumentation().targetContext.getString(R.string.virtual_crash_close)
        compose.onNodeWithText(close).performClick()
        compose.waitUntil(5_000) { compose.onAllNodesWithText(close).fetchSemanticsNodes().isEmpty() }
    }
}
