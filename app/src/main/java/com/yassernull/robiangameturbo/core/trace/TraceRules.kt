// Parses and validates Tracer watch/break rules
package com.yassernull.robiangameturbo.core.trace

object TraceRules {
    const val DEFAULT_COUNT = 100
    const val MAX_COUNT = 1_000_000
    const val REG_SP = 31
    const val REG_PC = 32

    enum class Kind { BREAK, WATCH, ON }

    enum class Action { LOG, DUMP, SNAPSHOT, COUNT }

    enum class Access(val code: Int) { WRITE(2), READ_WRITE(3) }

    enum class ErrorKind {
        UNKNOWN_COMMAND,
        MISSING_LOCATION,
        BAD_LOCATION,
        BAD_ACTION,
        BAD_LENGTH,
        BAD_COUNT,
        BAD_REGISTER,
        BAD_EXPRESSION,
        MISSING_WATCH,
        UNALIGNED,
        DUPLICATE_OPTION,
    }

    data class Location(val module: String?, val offset: Long)

    data class Rule(
        val line: Int,
        val kind: Kind,
        val location: Location,
        val deref: Boolean = false,
        val targetOffset: Long = 0,
        val register: Int = -1,
        val access: Access = Access.WRITE,
        val length: Int = 8,
        val action: Action = Action.LOG,
        val count: Int = DEFAULT_COUNT,
    )

    data class Error(val line: Int, val kind: ErrorKind, val token: String)

    data class Result(val rules: List<Rule>, val errors: List<Error>)

    private class Failure(val kind: ErrorKind, val token: String) : Exception()

    fun parse(text: String): Result {
        val rules = mutableListOf<Rule>()
        val errors = mutableListOf<Error>()
        text.lines().forEachIndexed { index, raw ->
            val line = raw.substringBefore('#').trim()
            if (line.isEmpty()) return@forEachIndexed
            try {
                rules += parseLine(index + 1, line.split(Regex("\\s+")))
            } catch (failure: Failure) {
                errors += Error(index + 1, failure.kind, failure.token)
            }
        }
        return Result(rules, errors)
    }

    fun encode(rules: List<Rule>): String = buildString {
        for (rule in rules) {
            val location = "${rule.location.module ?: "-"} 0x${rule.location.offset.toULong().toString(16)}"
            val tail = "${rule.access.code} ${rule.length} ${rule.action.name.lowercase()} ${rule.count}"
            when (rule.kind) {
                Kind.BREAK -> append("B ${rule.line} $location ${rule.action.name.lowercase()} ${rule.count}\n")
                Kind.WATCH -> append("W ${rule.line} ${if (rule.deref) 1 else 0} $location ${rule.targetOffset} $tail\n")
                Kind.ON -> append("O ${rule.line} $location ${rule.register} ${rule.targetOffset} $tail\n")
            }
        }
        append("end\n")
    }

    private fun parseLine(number: Int, tokens: List<String>): Rule {
        val command = tokens[0].lowercase()
        val location = tokens.getOrNull(1) ?: throw Failure(ErrorKind.MISSING_LOCATION, command)
        return when (command) {
            "break" -> {
                val options = parseOptions(tokens.drop(2), watch = false)
                Rule(number, Kind.BREAK, parseLocation(location), action = options.action, count = options.count)
            }
            "watch" -> {
                val target = parseWatchTarget(location)
                val options = parseOptions(tokens.drop(2), watch = true)
                checkAlignment(if (target.deref) target.offset else target.location.offset, options.length, location)
                Rule(number, Kind.WATCH, target.location, target.deref, target.offset, access = options.access, length = options.length, action = options.action, count = options.count)
            }
            "on" -> {
                if (tokens.getOrNull(2)?.lowercase() != "watch") throw Failure(ErrorKind.MISSING_WATCH, tokens.getOrNull(2) ?: command)
                val expression = tokens.getOrNull(3) ?: throw Failure(ErrorKind.BAD_EXPRESSION, "watch")
                val (register, offset) = parseRegisterExpression(expression)
                val options = parseOptions(tokens.drop(4), watch = true)
                Rule(number, Kind.ON, parseLocation(location), register = register, targetOffset = offset, access = options.access, length = options.length, action = options.action, count = options.count)
            }
            else -> throw Failure(ErrorKind.UNKNOWN_COMMAND, tokens[0])
        }
    }

    private data class Options(val action: Action, val access: Access, val length: Int, val count: Int)

    private fun parseOptions(tokens: List<String>, watch: Boolean): Options {
        var action: Action? = null
        var access: Access? = null
        var length: Int? = null
        var count: Int? = null
        for (token in tokens) {
            val lower = token.lowercase()
            when {
                lower.startsWith("count=") -> {
                    if (count != null) throw Failure(ErrorKind.DUPLICATE_OPTION, token)
                    count = lower.removePrefix("count=").toIntOrNull()?.takeIf { it in 1..MAX_COUNT }
                        ?: throw Failure(ErrorKind.BAD_COUNT, token)
                }
                watch && lower.startsWith("len=") -> {
                    if (length != null) throw Failure(ErrorKind.DUPLICATE_OPTION, token)
                    length = lower.removePrefix("len=").toIntOrNull()?.takeIf { it in setOf(1, 2, 4, 8) }
                        ?: throw Failure(ErrorKind.BAD_LENGTH, token)
                }
                watch && (lower == "w" || lower == "rw") -> {
                    if (access != null) throw Failure(ErrorKind.DUPLICATE_OPTION, token)
                    access = if (lower == "w") Access.WRITE else Access.READ_WRITE
                }
                else -> {
                    val parsed = Action.entries.firstOrNull { it.name.lowercase() == lower } ?: throw Failure(ErrorKind.BAD_ACTION, token)
                    if (action != null) throw Failure(ErrorKind.DUPLICATE_OPTION, token)
                    action = parsed
                }
            }
        }
        return Options(action ?: Action.LOG, access ?: Access.WRITE, length ?: 8, count ?: DEFAULT_COUNT)
    }

    private fun parseLocation(token: String): Location {
        if (token.startsWith("0x", ignoreCase = true)) {
            return Location(null, parseHex(token) ?: throw Failure(ErrorKind.BAD_LOCATION, token))
        }
        val plus = token.lastIndexOf('+')
        val module = if (plus > 0) token.substring(0, plus) else token
        val offset = if (plus > 0) parseHex(token.substring(plus + 1)) ?: throw Failure(ErrorKind.BAD_LOCATION, token) else 0L
        if (module.isBlank() || module.any { it.isWhitespace() || it == '[' || it == ']' } || plus == token.length - 1) {
            throw Failure(ErrorKind.BAD_LOCATION, token)
        }
        return Location(module, offset)
    }

    private data class WatchTarget(val location: Location, val deref: Boolean, val offset: Long)

    private fun parseWatchTarget(token: String): WatchTarget {
        if (!token.startsWith("[")) return WatchTarget(parseLocation(token), false, 0)
        val close = token.indexOf(']')
        if (close < 0) throw Failure(ErrorKind.BAD_EXPRESSION, token)
        val inner = token.substring(1, close)
        val rest = token.substring(close + 1)
        val offset = when {
            rest.isEmpty() -> 0L
            rest.startsWith("+") -> parseNumber(rest.substring(1))
            rest.startsWith("-") -> parseNumber(rest.substring(1))?.let { -it }
            else -> null
        } ?: throw Failure(ErrorKind.BAD_EXPRESSION, token)
        if (registerIndex(inner.substringBefore('+').substringBefore('-')) != null) throw Failure(ErrorKind.BAD_EXPRESSION, token)
        return WatchTarget(parseLocation(inner), true, offset)
    }

    private fun parseRegisterExpression(token: String): Pair<Int, Long> {
        if (!token.startsWith("[") || !token.endsWith("]")) throw Failure(ErrorKind.BAD_EXPRESSION, token)
        val inner = token.substring(1, token.length - 1)
        val split = inner.indexOfFirst { it == '+' || it == '-' }
        val name = if (split < 0) inner else inner.substring(0, split)
        val register = registerIndex(name) ?: throw Failure(ErrorKind.BAD_REGISTER, name.ifEmpty { token })
        if (split < 0) return register to 0L
        val magnitude = parseNumber(inner.substring(split + 1)) ?: throw Failure(ErrorKind.BAD_EXPRESSION, token)
        return register to if (inner[split] == '-') -magnitude else magnitude
    }

    private fun registerIndex(name: String): Int? = when (val lower = name.lowercase()) {
        "sp" -> REG_SP
        "pc" -> REG_PC
        "lr" -> 30
        "fp" -> 29
        else -> if (lower.startsWith("x")) lower.substring(1).toIntOrNull()?.takeIf { it in 0..30 && lower.length <= 3 } else null
    }

    private fun checkAlignment(address: Long, length: Int, token: String) {
        if ((address and 7L) + length > 8) throw Failure(ErrorKind.UNALIGNED, token)
    }

    private fun parseHex(text: String): Long? {
        if (!text.startsWith("0x", ignoreCase = true) || text.length < 3 || text.length > 18) return null
        return text.substring(2).toULongOrNull(16)?.toLong()
    }

    private fun parseNumber(text: String): Long? = if (text.startsWith("0x", ignoreCase = true)) parseHex(text) else text.toLongOrNull()?.takeIf { it >= 0 }
}
