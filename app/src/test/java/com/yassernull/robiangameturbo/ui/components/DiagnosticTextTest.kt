package com.yassernull.robiangameturbo.ui.components

import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

class DiagnosticTextTest {
    @Test
    fun multiMegabyteUnbrokenLogKeepsAllContentInBoundedChunks() {
        val text = "x".repeat(2 * 1024 * 1024)
        val chunks = diagnosticChunks(text)
        assertEquals(text, chunks.joinToString(""))
        assertTrue(chunks.all { it.length <= 512 })
    }

    @Test
    fun retainsNewlinesBlankLinesAndUnicodeAcrossBoundaries() {
        val text = "\n\r\n" + ("line\r\n\n" + "x".repeat(510) + "🐈").repeat(1000) + "\n"
        val chunks = diagnosticChunks(text)
        assertEquals(text, chunks.joinToString(""))
        assertTrue(chunks.all { it.length <= 512 && !it.last().isHighSurrogate() && !it.first().isLowSurrogate() })
    }

    @Test
    fun emptyLogHasNoRowsAndSmallLogsKeepTheirText() {
        assertTrue(diagnosticChunks("").isEmpty())
        assertEquals(listOf("short\nreport"), diagnosticChunks("short\nreport"))
    }
}
