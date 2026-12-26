// Tests Tracer rule parsing, validation and encoding
package com.yassernull.robiangameturbo.core.trace

import com.yassernull.robiangameturbo.core.trace.TraceRules.Access
import com.yassernull.robiangameturbo.core.trace.TraceRules.Action
import com.yassernull.robiangameturbo.core.trace.TraceRules.ErrorKind
import com.yassernull.robiangameturbo.core.trace.TraceRules.Kind
import com.yassernull.robiangameturbo.core.trace.TraceRules.Location
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

class TraceRulesTest {
    private fun single(text: String): TraceRules.Rule {
        val result = TraceRules.parse(text)
        assertEquals(emptyList<TraceRules.Error>(), result.errors)
        assertEquals(1, result.rules.size)
        return result.rules.single()
    }

    private fun error(text: String): TraceRules.Error = TraceRules.parse(text).errors.single()

    @Test
    fun parsesExampleRules() {
        val result = TraceRules.parse("break img+0xda92ac log\non img+0xda92ac watch [x0+0x400] w len=8 snapshot")
        assertTrue(result.errors.isEmpty())
        val (breakRule, onRule) = result.rules
        assertEquals(Kind.BREAK, breakRule.kind)
        assertEquals(Location("img", 0xda92ac), breakRule.location)
        assertEquals(Action.LOG, breakRule.action)
        assertEquals(Kind.ON, onRule.kind)
        assertEquals(Location("img", 0xda92ac), onRule.location)
        assertEquals(0, onRule.register)
        assertEquals(0x400L, onRule.targetOffset)
        assertEquals(Access.WRITE, onRule.access)
        assertEquals(8, onRule.length)
        assertEquals(Action.SNAPSHOT, onRule.action)
        assertEquals(2, onRule.line)
    }

    @Test
    fun parsesLocations() {
        assertEquals(Location(null, 0x7a0004fe20L), single("break 0x7a0004fe20").location)
        assertEquals(Location("libc.so", 0x4fe20), single("break libc.so+0x4fe20").location)
        assertEquals(Location("libc++_shared.so", 0x10), single("break libc++_shared.so+0x10").location)
        assertEquals(Location("libgame.so", 0), single("break libgame.so").location)
        assertEquals(Location(null, -0x10L), single("break 0xfffffffffffffff0").location)
    }

    @Test
    fun appliesDefaultsAndOptions() {
        val defaults = single("watch libgame.so+0x1000")
        assertEquals(Access.WRITE, defaults.access)
        assertEquals(8, defaults.length)
        assertEquals(Action.LOG, defaults.action)
        assertEquals(TraceRules.DEFAULT_COUNT, defaults.count)
        val custom = single("WATCH libgame.so+0x1004 rw len=4 dump count=5")
        assertEquals(Access.READ_WRITE, custom.access)
        assertEquals(4, custom.length)
        assertEquals(Action.DUMP, custom.action)
        assertEquals(5, custom.count)
        assertEquals(Action.COUNT, single("break 0x1000 count").action)
        assertEquals(7, single("break 0x1000 snapshot count=7").count)
    }

    @Test
    fun parsesDereferencedWatch() {
        val rule = single("watch [libgame.so+0x2000]+0x18 w len=8")
        assertTrue(rule.deref)
        assertEquals(Location("libgame.so", 0x2000), rule.location)
        assertEquals(0x18L, rule.targetOffset)
        assertEquals(-8L, single("watch [0x7000]-8").targetOffset)
    }

    @Test
    fun parsesRegisters() {
        assertEquals(30, single("on 0x1000 watch [lr]").register)
        assertEquals(29, single("on 0x1000 watch [fp+0x10]").register)
        assertEquals(TraceRules.REG_SP, single("on 0x1000 watch [sp-16]").register)
        assertEquals(-16L, single("on 0x1000 watch [sp-16]").targetOffset)
        assertEquals(19, single("on 0x1000 watch [X19+0x8] rw len=4 count").register)
    }

    @Test
    fun ignoresCommentsAndBlankLines() {
        val result = TraceRules.parse("# find the NULL writer\n\nbreak 0x1000 # entry\n   \n")
        assertTrue(result.errors.isEmpty())
        assertEquals(3, result.rules.single().line)
    }

    @Test
    fun reportsSyntaxErrorsWithLine() {
        assertEquals(TraceRules.Error(1, ErrorKind.UNKNOWN_COMMAND, "brake"), error("brake 0x10"))
        assertEquals(ErrorKind.MISSING_LOCATION, error("break").kind)
        assertEquals(ErrorKind.BAD_LOCATION, error("break 0xzz").kind)
        assertEquals(ErrorKind.BAD_LOCATION, error("break img+12").kind)
        assertEquals(ErrorKind.BAD_LOCATION, error("break img+").kind)
        assertEquals(ErrorKind.BAD_ACTION, error("break 0x10 jump").kind)
        assertEquals(ErrorKind.BAD_ACTION, error("break 0x10 w").kind)
        assertEquals(ErrorKind.BAD_LENGTH, error("watch 0x10 len=3").kind)
        assertEquals(ErrorKind.BAD_COUNT, error("break 0x10 count=0").kind)
        assertEquals(ErrorKind.BAD_COUNT, error("break 0x10 count=abc").kind)
        assertEquals(TraceRules.Error(1, ErrorKind.BAD_REGISTER, "x31"), error("on 0x10 watch [x31+0x8]"))
        assertEquals(ErrorKind.BAD_EXPRESSION, error("on 0x10 watch x0+0x8").kind)
        assertEquals(ErrorKind.BAD_EXPRESSION, error("on 0x10 watch [x0+zz]").kind)
        assertEquals(ErrorKind.BAD_EXPRESSION, error("watch [x0+0x8]").kind)
        assertEquals(ErrorKind.MISSING_WATCH, error("on 0x10 break").kind)
        assertEquals(ErrorKind.UNALIGNED, error("watch 0x1006 len=4").kind)
        assertEquals(ErrorKind.UNALIGNED, error("watch img+0x1004 len=8").kind)
        assertEquals(ErrorKind.DUPLICATE_OPTION, error("break 0x10 log dump").kind)
        assertEquals(ErrorKind.DUPLICATE_OPTION, error("watch 0x10 w rw").kind)
    }

    @Test
    fun reportsEveryBadLine() {
        val result = TraceRules.parse("break 0x10\nfoo\nwatch 0x10 len=9\nbreak img+0x20")
        assertEquals(listOf(2, 3), result.errors.map { it.line })
        assertEquals(listOf(1, 4), result.rules.map { it.line })
    }

    @Test
    fun encodesForTheNativeTracer() {
        val rules = TraceRules.parse(
            "break img+0xda92ac log\n" +
                "on img+0xda92ac watch [x0+0x400] w len=8 snapshot\n" +
                "watch [libgame.so+0x2000]-0x8 rw len=4 dump count=3\n" +
                "break 0x7a0004fe20 count",
        ).rules
        assertEquals(
            "B 1 img 0xda92ac log 100\n" +
                "O 2 img 0xda92ac 0 1024 2 8 snapshot 100\n" +
                "W 3 1 libgame.so 0x2000 -8 3 4 dump 3\n" +
                "B 4 - 0x7a0004fe20 count 100\n" +
                "end\n",
            TraceRules.encode(rules),
        )
    }
}
