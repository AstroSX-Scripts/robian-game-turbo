// Puts the graphics engine and its in-game menu into a game's APK, on the phone. The same as tools/apk_patch/patch_apk.py
package com.yassernull.robiangameturbo.patch

import com.yassernull.robiangameturbo.R
import java.io.File
import java.io.OutputStream

private const val LIBRARY = "librobian_embed.so"
private const val PROVIDER = "robian.embed.BootstrapProvider"
private const val OTHER_PROVIDERS = "robian.embed.Processes\$P"
private const val MOST_PROCESSES = 16 // the main one and the classes of Processes.java
private const val FACTORY = "robian.embed.Components"
private const val MENU_SERVICE = "robian.embed.MenuService"
private const val MENU_PROCESS = ":robian_menu"
private const val OVERLAY = "android.permission.SYSTEM_ALERT_WINDOW"
private const val APPLICATION = "manifest/application"
private const val SPLITS_REQUIRED = "com.android.vending.splits.required"
private val ABIS = listOf("arm64-v8a", "armeabi-v7a")
private val OTHER_COPIES = setOf(LIBRARY, "librgt_game_turbo.so") // the second: from the older scripts
private val NATIVE = Regex("lib/([^/]+)/[^/]+\\.so")

/** What every game gets. The app's build makes the first two (tools/apk_patch/build_parts.py); [app] is its own APK, with the menu. */
internal class PatchParts(val dex: () -> ByteArray, val library: (abi: String) -> ByteArray, val app: File)

internal enum class PatchStep(val title: Int) {
    COPYING(R.string.patch_step_copying),
    READING(R.string.patch_step_reading),
    WRITING(R.string.patch_step_writing),
    SIGNING(R.string.patch_step_signing),
}

/** [parts] are the finished APKs by their names in [archive], which is null for a game that is one APK. */
internal class PatchedGame(val packageName: String, val sets: List<GameSet>, private val parts: Map<String, GamePart>, private val archive: File?, val key: ApkKey?) {
    /** Writes the game as a file of the kind it came in. */
    fun save(out: OutputStream, alive: () -> Unit) {
        if (archive == null) {
            sets.first().base.file.inputStream().use { it.copyWhile(out, alive) }
        } else {
            GameArchive.replace(archive, out, parts.mapValues { it.value.file }, alive)
        }
    }
}

/** A base APK and its splits. */
internal class GameSet(val base: GamePart, val splits: List<GamePart>) {
    val all get() = listOf(base) + splits
}

internal class GamePatcher(private val parts: PatchParts, private val work: File, private val alive: () -> Unit, private val step: (PatchStep) -> Unit) {
    /** Patches [source], which goes, into files in [work]. Without a [key] they stay unsigned. */
    fun patch(source: File, key: ApkKey?): PatchedGame {
        step(PatchStep.READING)
        val inner = GameArchive.apks(source)
        val files = if (inner.isEmpty()) mapOf(source.name to source) else GameArchive.extract(source, inner, work, alive)
        val found = files.mapValues { GamePart.read(it.value) }
        val sets = sets(found)
        addEngine(sets)
        // Android installs the parts of a game only when one key signed them all, so those that do not change are signed too.
        for (part in found.values) {
            step(PatchStep.WRITING)
            val unsigned = File(work, part.file.name + ".unsigned")
            ApkZip.addFiles(part.file, unsigned, part.files, alive)
            part.file.delete()
            part.file = unsigned
            if (key != null) {
                step(PatchStep.SIGNING)
                val signed = File(work, unsigned.name.removeSuffix(".unsigned") + ".signed")
                key.sign(unsigned, signed)
                unsigned.delete()
                part.file = signed
                alive()
            }
        }
        val manifest = sets.first().base.manifest
        return PatchedGame(manifest.textOf(manifest.first("manifest")!!, "package"), sets, found, source.takeIf { inner.isNotEmpty() }, key)
    }

    /** Fills in the files each part gets. */
    private fun addEngine(sets: List<GameSet>) {
        val places = sets.map { set ->
            inspect(set.all.flatMap { it.names }, set.base.manifest, set.splits.isNotEmpty())
            libraryPlaces(set)
        }
        val menu = File(work, "menu.gz")
        val version = MenuPack.pack(parts.app, menu, alive)
        val packed = Payload.of(menu)
        val dex = Payload.of(parts.dex())
        for (set in sets) {
            val free = generateSequence(1) { it + 1 }.map { if (it == 1) "classes.dex" else "classes$it.dex" }.first { it !in set.base.names }
            set.base.files["AndroidManifest.xml"] = Payload.of(patchManifest(set.base.raw, set.splits.map { it.manifest }))
            set.base.files[free] = dex
            set.base.files["assets/robian/menu.gz"] = packed
            set.base.files["assets/robian/built"] = Payload.of("${ownFactory(set.base.manifest)}\n$version\n".toByteArray())
        }
        for (abi in ABIS) {
            val having = places.flatMap { it[abi].orEmpty() }
            if (having.isEmpty()) continue
            val library = Payload.of(parts.library(abi))
            having.forEach { it.files["lib/$abi/$LIBRARY"] = library }
        }
    }

    companion object {
        /** Each base with its splits. An archive keeps complete APKs and split ones in folders of their own. */
        fun sets(parts: Map<String, GamePart>): List<GameSet> = parts.entries.groupBy({ it.key.substringBeforeLast('/', "") }, { it.value }).values.flatMap { members ->
            val (bases, splits) = members.partition { it.split.isEmpty() }
            bases.map { GameSet(it, splits) }
        }.ifEmpty { throw PatchException(R.string.patch_error_one_part) }

        /** Refuses the games this cannot patch. */
        fun inspect(names: List<String>, manifest: BinaryManifest, hasSplits: Boolean) {
            if (names.any { it.substringAfterLast('/') in OTHER_COPIES }) throw PatchException(R.string.patch_error_already)
            val top = manifest.first("manifest")
            if (top == null || manifest.first(APPLICATION) == null) throw PatchException(R.string.patch_error_manifest)
            if (hasSplits) return
            fun set(value: Any?) = value != null && value != 0 && value != ""
            val required = set(manifest.value(top, "isSplitRequired")) ||
                set(manifest.value(top, "requiredSplitTypes")) ||
                manifest.all("$APPLICATION/meta-data").any { manifest.value(it, "name") == SPLITS_REQUIRED && set(manifest.value(it, "value")) }
            if (required) throw PatchException(R.string.patch_error_one_part)
        }

        /** The game's own ABIs: one more would make Android pick it and miss the game's libraries. */
        fun chooseAbis(names: List<String>): List<String> {
            val own = names.mapNotNull { NATIVE.matchEntire(it)?.groupValues?.get(1) }.toSortedSet()
            if (own.isEmpty()) return ABIS.take(1)
            return ABIS.filter { it in own }.ifEmpty { throw PatchException(R.string.patch_error_abi, own.joinToString()) }
        }

        /**
         * The parts that get the engine's library, by ABI: beside the game's own libraries, so that a phone which gets
         * those gets it too. An archive may hold several variants of the split for an ABI.
         */
        fun libraryPlaces(set: GameSet): Map<String, List<GamePart>> = chooseAbis(set.all.flatMap { it.names }).associateWith { abi ->
            val having = set.all.filter { part -> part.names.any { it.startsWith("lib/$abi/") } }
            when {
                having.isEmpty() || set.base in having -> listOf(set.base)
                else -> having.filter { it.split == "config." + abi.replace('-', '_') }.ifEmpty { having.take(1) }
            }
        }

        /** The processes the game and its splits show activities in; "" is the application's own. */
        fun processes(manifest: BinaryManifest, splits: List<BinaryManifest>): List<String> {
            val own = manifest.textOf(manifest.first(APPLICATION)!!, "process").ifEmpty { manifest.textOf(manifest.first("manifest")!!, "package") }
            val others = (listOf(manifest) + splits).flatMap { part ->
                part.all("$APPLICATION/activity").map { part.textOf(it, "process") }
            }.filter { it.isNotEmpty() && it != own }
            val found = listOf("") + others.distinct()
            if (found.size > MOST_PROCESSES) throw PatchException(R.string.patch_error_processes)
            return found
        }

        /** The full name of the class the game has Android create its components with, or "". */
        fun ownFactory(manifest: BinaryManifest): String {
            val name = manifest.value(manifest.first(APPLICATION)!!, "appComponentFactory") ?: return ""
            if (name !is String) throw PatchException(R.string.patch_error_manifest)
            val packageName = manifest.textOf(manifest.first("manifest")!!, "package")
            return when {
                name.startsWith(".") -> packageName + name
                "." in name || name.isEmpty() -> name
                else -> "$packageName.$name"
            }
        }

        fun patchManifest(raw: ByteArray, splits: List<BinaryManifest>): ByteArray {
            val manifest = BinaryManifest(raw)
            val packageName = manifest.textOf(manifest.first("manifest")!!, "package")
            val processes = processes(manifest, splits)
            manifest.setTrue(manifest.first(APPLICATION)!!, "hasCode")
            processes.forEachIndexed { number, process ->
                val attributes = mutableMapOf<String, Any>(
                    "name" to if (number == 0) PROVIDER else OTHER_PROVIDERS + number,
                    "exported" to false,
                    "authorities" to packageName + ".robian.embed" + if (number == 0) "" else number,
                    "initOrder" to 1000,
                )
                if (process.isNotEmpty()) attributes["process"] = process
                manifest.addElement(manifest.first(APPLICATION)!!, "provider", attributes)
            }
            manifest.addElement(manifest.first(APPLICATION)!!, "service", mapOf("name" to MENU_SERVICE, "exported" to false, "process" to MENU_PROCESS))
            manifest.setText(manifest.first(APPLICATION)!!, "appComponentFactory", FACTORY)
            if (manifest.all("manifest/uses-permission").none { manifest.value(it, "name") == OVERLAY }) {
                manifest.addElement(manifest.first("manifest")!!, "uses-permission", mapOf("name" to OVERLAY))
            }
            return manifest.pack()
        }
    }
}
