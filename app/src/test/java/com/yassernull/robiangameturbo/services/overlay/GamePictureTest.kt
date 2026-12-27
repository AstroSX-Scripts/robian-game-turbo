package com.yassernull.robiangameturbo.services.overlay

import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test
import java.nio.ByteBuffer

class GamePictureTest {
    private val red = 0xffff0000.toInt()
    private val blue = 0xff0000ff.toInt()

    private fun answer(number: Int, width: Int, height: Int, part: IntArray, vararg pixels: Int): ByteArray {
        val out = ByteBuffer.allocate(4 * (7 + pixels.size))
        (intArrayOf(number, width, height) + part + pixels).forEach(out::putInt)
        return out.array()
    }

    @Test
    fun answerIsReadAndMadeSolid() {
        val reply = readGamePicture(answer(5, 2, 1, intArrayOf(0, 0, 1000, 1000), 0x00ff0000, blue))!!
        assertEquals(5, reply.number)
        assertArrayEquals(intArrayOf(red, blue), reply.picture!!.argb)
    }

    @Test
    fun damagedAndEmptyAnswers() {
        val whole = answer(5, 2, 1, intArrayOf(0, 0, 1000, 1000), red, blue)
        assertNull(readGamePicture(whole.copyOf(whole.size - 1)))
        assertNull(readGamePicture(ByteArray(3)))
        assertNull(readGamePicture(answer(5, 100_000, 100_000, IntArray(4))))
        assertNull(readGamePicture(answer(5, 0, 0, IntArray(4)))!!.picture)
    }

    @Test
    fun blurKeepsAPlainColorAndMixesAnEdge() {
        val plain = blurred(Pixels(3, 3, IntArray(9) { red }), 4)
        assertArrayEquals(IntArray(9) { red }, plain.argb)
        val edge = blurred(Pixels(8, 1, IntArray(8) { if (it < 4) red else blue }), 1).argb
        val reds = edge.map { it shr 16 and 0xff }
        assertEquals(reds.sortedDescending(), reds)
        assert(reds[3] in 1..254 && reds[4] in 1..254)
    }

    @Test
    fun cutTakesTheRectangleUnderThePanel() {
        val pixels = Pixels(4, 2, IntArray(8) { it })
        val whole = GamePictureReply(1, pixels, intArrayOf(0, 0, 1000, 1000))
        assertArrayEquals(intArrayOf(2, 3, 6, 7), whole.under(.5f, 0f, 1f, 1f)!!.argb)
        // The picture covers the right half of the window: its edge stands for the rest.
        val half = GamePictureReply(1, pixels, intArrayOf(500, 0, 500, 1000))
        assertArrayEquals(intArrayOf(0, 4), half.under(0f, 0f, .25f, 1f)!!.argb)
    }

    private fun wait(): Pair<PictureWait<String>, MutableList<String?>> {
        val opened = mutableListOf<String?>()
        return PictureWait<String> { opened += it } to opened
    }

    @Test
    fun opensWithThePictureWhicheverComesFirst() {
        val (first, firstOpened) = wait()
        first.asked(1)
        first.arrived(1, "a")
        assertEquals(false, first.tapped())
        assertEquals(listOf<String?>("a"), firstOpened)

        val (then, thenOpened) = wait()
        then.asked(1)
        assertEquals(true, then.tapped())
        then.arrived(1, "b")
        then.timedOut()
        assertEquals(listOf<String?>("b"), thenOpened)
    }

    @Test
    fun aLatePictureIsNotUsed() {
        val (wait, opened) = wait()
        wait.asked(1)
        wait.tapped()
        wait.timedOut()
        wait.arrived(1, "late")
        assertEquals(listOf<String?>(null), opened)
        wait.asked(2)
        wait.arrived(1, "old")
        wait.tapped()
        wait.timedOut()
        assertEquals(listOf<String?>(null, null), opened)
    }

    @Test
    fun cancelledNeverOpensAndNoRequestOpensAtOnce() {
        val (wait, opened) = wait()
        wait.asked(1)
        wait.tapped()
        wait.cancel()
        wait.arrived(1, "a")
        wait.timedOut()
        assertEquals(emptyList<String?>(), opened)
        assertEquals(false, wait.tapped())
        assertEquals(listOf<String?>(null), opened)
    }
}
