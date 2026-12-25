package com.yassernull.robiangameturbo.ui.components

import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.key
import androidx.compose.runtime.produceState
import androidx.compose.ui.Modifier
import androidx.compose.ui.unit.dp
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext

/** Bound text layout/draw work even for logs containing a single enormous line. */
internal fun diagnosticChunks(text: String, maxChars: Int = 512): List<String> {
    require(maxChars >= 2)
    val chunks = ArrayList<String>()
    var start = 0
    while (start < text.length) {
        var end = (start + maxChars).coerceAtMost(text.length)
        if (end < text.length) {
            var newline = end - 1
            while (newline >= start && text[newline] != '\n') newline--
            if (newline >= start) end = newline + 1
            // Keep surrogate pairs intact when a long line needs splitting.
            if (text[end - 1].isHighSurrogate() && text[end].isLowSurrogate()) end--
        }
        chunks.add(text.substring(start, end))
        start = end
    }
    return chunks
}

/** Full text remains available to the caller's copy/export actions. */
@Suppress("ktlint:standard:function-naming") // Composable public APIs use PascalCase.
@Composable
fun DiagnosticText(text: String, modifier: Modifier = Modifier) {
    key(text) {
        val chunks by produceState<List<String>>(emptyList(), text) {
            value = withContext(Dispatchers.Default) { diagnosticChunks(text) }
        }
        LazyColumn(modifier.fillMaxWidth().heightIn(max = 360.dp)) {
            items(count = chunks.size, key = { it }, contentType = { "diagnostic-text" }) { index ->
                // A row boundary already supplies the final line break.
                Text(chunks[index].removeSuffix("\n").removeSuffix("\r"))
            }
        }
    }
}
