// Installs a patched game, whether it is one APK or several
package com.yassernull.robiangameturbo.core.patch

import android.app.PendingIntent
import android.content.Context
import android.content.Intent
import android.content.pm.PackageInstaller
import android.content.pm.PackageManager
import android.os.Build
import com.yassernull.robiangameturbo.R
import java.security.MessageDigest

private val CONFIG_ABIS = setOf("arm64_v8a", "armeabi_v7a", "armeabi", "x86", "x86_64")

internal object GameInstaller {
    const val ACTION = "com.yassernull.robiangameturbo.PATCHED_GAME_INSTALL"

    /**
     * The parts of a game for a phone with [sdk] and [abis]. An archive may hold the game several times:
     * in variants for newer Android versions, and as complete APKs beside the split one, which is preferred.
     */
    fun choose(sets: List<GameSet>, sdk: Int, abis: Collection<String>): List<GamePart> {
        val names = abis.map { it.replace('-', '_') }
        fun fits(part: GamePart): Boolean {
            if (part.minSdk > sdk) return false
            if (part.split.isNotEmpty()) return part.split.substringAfterLast('.').let { it !in CONFIG_ABIS || it in names }
            val own = part.names.filter { it.startsWith("lib/") && it.endsWith(".so") }
            return own.isEmpty() || own.any { name -> abis.any { name.startsWith("lib/$it/") } }
        }
        val split = sets.filter { it.splits.isNotEmpty() }
        val parts = (split.ifEmpty { sets }.map { it.base } + split.firstOrNull()?.splits.orEmpty()).filter(::fits)
            .groupBy { it.split }.values.map { same -> same.maxBy { it.minSdk } }
        if (parts.none { it.split.isEmpty() }) throw PatchException(R.string.patch_error_android)
        return parts
    }

    /** Hands the game to Android, which asks the user and answers with a broadcast of [ACTION]. */
    fun install(context: Context, game: PatchedGame, alive: () -> Unit) {
        val parts = choose(game.sets, Build.VERSION.SDK_INT, Build.SUPPORTED_ABIS.toList())
        val installer = context.packageManager.packageInstaller
        val params = PackageInstaller.SessionParams(PackageInstaller.SessionParams.MODE_FULL_INSTALL)
        params.setAppPackageName(game.packageName)
        params.setSize(parts.sumOf { it.file.length() })
        val id = installer.createSession(params)
        try {
            installer.openSession(id).use { session ->
                parts.forEachIndexed { number, part ->
                    session.openWrite("$number.apk", 0, part.file.length()).use { out ->
                        part.file.inputStream().use { it.copyWhile(out, alive) }
                        session.fsync(out)
                    }
                }
                val flags = PendingIntent.FLAG_UPDATE_CURRENT or if (Build.VERSION.SDK_INT >= 31) PendingIntent.FLAG_MUTABLE else 0
                val answer = PendingIntent.getBroadcast(context, id, Intent(ACTION).setPackage(context.packageName), flags)
                session.commit(answer.intentSender)
            }
        } catch (error: Throwable) {
            runCatching { installer.abandonSession(id) }
            throw error
        }
    }

    /** Whether the installed game has another signer than [key]: Android then refuses this one until that is uninstalled. */
    @Suppress("DEPRECATION")
    fun conflicts(context: Context, packageName: String, key: ApkKey): Boolean {
        val signers = try {
            if (Build.VERSION.SDK_INT >= 28) {
                context.packageManager.getPackageInfo(packageName, PackageManager.GET_SIGNING_CERTIFICATES).signingInfo?.apkContentsSigners
            } else {
                context.packageManager.getPackageInfo(packageName, PackageManager.GET_SIGNATURES).signatures
            }
        } catch (_: PackageManager.NameNotFoundException) {
            return false
        }
        return signers.orEmpty().none { MessageDigest.getInstance("SHA-256").digest(it.toByteArray()).toHex() == key.digest }
    }
}
