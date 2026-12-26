package com.yassernull.robiangameturbo.services.overlay

import com.yassernull.robiangameturbo.core.managers.DeviceStats
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class OverlayItemsTest {
    @Test
    fun oldProfilesKeepTheirCounters() {
        assertEquals(emptyList<OverlayItem>(), OverlayItems.shown(emptyMap()))
        assertEquals(listOf(OverlayItem.FPS, OverlayItem.GENERATED), OverlayItems.shown(mapOf("VIRTUAL_FPS_OVERLAY" to "true")))
        assertEquals(
            listOf(OverlayItem.FPS, OverlayItem.GENERATED, OverlayItem.MS),
            OverlayItems.shown(mapOf("VIRTUAL_FPS_OVERLAY" to "true", "VIRTUAL_MS_COUNTER" to "true")),
        )
    }

    @Test
    fun everyItemTurnsOnAndOffAlone() {
        for (item in OverlayItem.entries) {
            val on = OverlayItems.toggle(item, true, emptyMap())
            assertEquals(listOf(item), OverlayItems.shown(on))
            assertEquals(item.fromEngine, on[OverlayItems.ENGINE_KEY].toBoolean())
            assertTrue(OverlayItems.shown(on + OverlayItems.toggle(item, false, on)).isEmpty())
        }
        val both = mapOf("VIRTUAL_FPS_OVERLAY" to "true")
        val left = both + OverlayItems.toggle(OverlayItem.FPS, false, both)
        assertEquals(listOf(OverlayItem.GENERATED), OverlayItems.shown(left))
        assertFalse((left + OverlayItems.toggle(OverlayItem.GENERATED, false, left))[OverlayItems.ENGINE_KEY].toBoolean())
    }

    @Test
    fun itemsMoveAndStayInTheList() {
        val first = OverlayItems.move(OverlayItem.PING, -20, emptyMap())
        assertEquals(OverlayItem.PING, OverlayItems.order(first).first())
        assertEquals(OverlayItem.entries.toSet(), OverlayItems.order(first).toSet())
        assertEquals(listOf(OverlayItem.FPS, OverlayItem.PING), OverlayItems.order(OverlayItems.move(OverlayItem.PING, 1, first)).take(2))
        assertEquals(OverlayItem.entries.toList(), OverlayItems.order(mapOf(OverlayItems.ORDER_KEY to "nonsense,fps,fps")))
    }

    @Test
    fun theGraphKeepsTheItemsAsTheyWere() {
        val graph = OverlayItems.toggleGraph(true, emptyMap())
        assertTrue(OverlayItems.graph(graph))
        assertTrue(OverlayItems.shown(graph).isEmpty())
        val fps = graph + OverlayItems.toggle(OverlayItem.FPS, true, graph)
        assertTrue(OverlayItems.graph(fps))
        assertEquals(listOf(OverlayItem.FPS), OverlayItems.shown(fps))
        val off = fps + OverlayItems.toggle(OverlayItem.FPS, false, fps)
        assertTrue(off[OverlayItems.ENGINE_KEY].toBoolean())
        assertFalse((off + OverlayItems.toggleGraph(false, off))[OverlayItems.ENGINE_KEY].toBoolean())
        assertEquals(OverlayItems.DEFAULT_CORNER_DP, OverlayItems.cornerDp(emptyMap()))
        assertEquals(OverlayItems.MAX_CORNER_DP, OverlayItems.cornerDp(mapOf(OverlayItems.CORNER_KEY to "99")))
        assertEquals(OverlayItems.DEFAULT_BLUR, OverlayItems.blur(emptyMap()))
        assertEquals(0, OverlayItems.blur(mapOf(OverlayItems.BLUR_KEY to "-5")))
    }

    @Test
    fun memoryIsCountedInGigabytes() {
        val gib = 1024L * 1024 * 1024
        val (used, total) = DeviceStats.memoryGib((5.3 * gib).toLong(), (7.4 * gib).toLong())!!
        assertEquals(5.3, used, 0.01)
        assertEquals(8, total)
        assertNull(DeviceStats.memoryGib(0, 0))
    }
}
