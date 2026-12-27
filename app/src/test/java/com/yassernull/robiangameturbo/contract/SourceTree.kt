package com.yassernull.robiangameturbo.contract

import java.io.File

/** The repository's own files, for tests that compare its parts. */
internal object SourceTree {
    val root: File = generateSequence(File("").absoluteFile) { it.parentFile }.first { File(it, "engine/SOURCES.txt").isFile }

    fun text(path: String): String = File(root, path).readText()

    fun files(path: String, vararg extensions: String): List<File> = File(root, path).walkTopDown().filter { it.isFile && it.extension in extensions }.toList()
}
