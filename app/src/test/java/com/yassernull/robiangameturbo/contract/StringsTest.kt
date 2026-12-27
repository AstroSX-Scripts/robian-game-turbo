// The app's texts: every one in both languages, with the same places for values.
package com.yassernull.robiangameturbo.contract

import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test
import org.w3c.dom.Element
import java.io.File
import javax.xml.parsers.DocumentBuilderFactory

class StringsTest {
    private val res = "app/src/main/res"
    private val place = Regex("""%(?:(\d+)\$)?[-+ 0,#(]*\d*(?:\.\d+)?([a-zA-Z])""")

    private fun entries(folder: String): Map<String, Element> = SourceTree.files("$res/$folder", "xml")
        .flatMap { file -> children(file).filter { it.tagName in setOf("string", "plurals", "string-array") } }
        .associateBy { it.getAttribute("name") }

    private fun children(file: File): List<Element> {
        val nodes = DocumentBuilderFactory.newInstance().newDocumentBuilder().parse(file).documentElement.childNodes
        return (0 until nodes.length).mapNotNull { nodes.item(it) as? Element }
    }

    private fun texts(entry: Element): List<String> = if (entry.tagName == "string") listOf(entry.textContent) else entry.getElementsByTagName("item").let { items -> (0 until items.length).map { items.item(it).textContent } }

    private fun places(text: String): Set<String> {
        var next = 0
        return place.findAll(text.replace("%%", "")).map { "${it.groupValues[1].ifEmpty { (++next).toString() }}${it.groupValues[2]}" }.toSet()
    }

    private val english = entries("values").filterValues { it.getAttribute("translatable") != "false" }
    private val arabic = entries("values-ar")

    @Test
    fun everyTextIsInBothLanguages() {
        assertTrue("found too few texts", english.size > 100)
        assertEquals("missing in Arabic", emptySet<String>(), english.keys - arabic.keys)
        assertEquals("only in Arabic", emptySet<String>(), arabic.keys - english.keys)
    }

    @Test
    fun valuesHaveTheSamePlaces() {
        // formatted="false": shown as it is, a % in it is only a percent sign.
        val wrong = english.keys.intersect(arabic.keys).filter { english.getValue(it).getAttribute("formatted") != "false" }.filter { name ->
            val wanted = texts(english.getValue(name)).flatMap(::places).toSet()
            // A plural may leave the number out for one and two.
            val got = texts(arabic.getValue(name)).flatMap(::places).toSet()
            wanted != got
        }
        assertEquals(emptyList<String>(), wrong)
    }

    @Test
    fun noTextIsEmpty() {
        assertEquals(emptyList<String>(), (english + arabic).filterValues { entry -> texts(entry).any { it.isBlank() } }.keys.toList())
    }
}
