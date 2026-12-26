// A game's context with the resources of this app, which is not installed but lies in a file
package com.yassernull.robiangameturbo.core.embed

import android.content.ComponentCallbacks
import android.content.Context
import android.content.ContextWrapper
import android.content.SharedPreferences
import android.content.pm.PackageManager
import android.content.res.AssetManager
import android.content.res.Configuration
import android.content.res.Resources
import android.os.Bundle
import android.view.Display
import com.yassernull.robiangameturbo.R
import java.io.File

/** Files and preferences are kept apart from the game's own. */
internal class ArchiveContext private constructor(base: Context, private val archive: Resources) : ContextWrapper(base) {
    private val look by lazy { archive.newTheme().apply { applyStyle(R.style.Theme_RobianGameTurbo, true) } }

    override fun getResources(): Resources = archive
    override fun getAssets(): AssetManager = archive.assets
    override fun getTheme(): Resources.Theme = look
    override fun setTheme(resid: Int) = look.applyStyle(resid, true)
    override fun getClassLoader(): ClassLoader = ArchiveContext::class.java.classLoader!!
    override fun getApplicationContext(): Context = baseContext.applicationContext.let { if (it == null || it === baseContext) this else ArchiveContext(it, archive) }
    override fun getSharedPreferences(name: String, mode: Int): SharedPreferences = super.getSharedPreferences("robian_$name", mode)
    override fun getFilesDir(): File = File(super.getFilesDir(), "robian")

    override fun createDisplayContext(display: Display): Context = ArchiveContext(super.createDisplayContext(display), archive)
    override fun createWindowContext(type: Int, options: Bundle?): Context = ArchiveContext(super.createWindowContext(type, options), archive)
    override fun createWindowContext(display: Display, type: Int, options: Bundle?): Context = ArchiveContext(super.createWindowContext(display, type, options), archive)
    override fun createAttributionContext(attributionTag: String?): Context = ArchiveContext(super.createAttributionContext(attributionTag), archive)

    @Suppress("DEPRECATION")
    override fun createConfigurationContext(overrideConfiguration: Configuration): Context {
        val changed = Configuration(archive.configuration).apply { updateFrom(overrideConfiguration) }
        return ArchiveContext(super.createConfigurationContext(overrideConfiguration), Resources(archive.assets, archive.displayMetrics, changed))
    }

    // Android's own versions ask getApplicationContext(), which leads back here.
    override fun registerComponentCallbacks(callback: ComponentCallbacks) = baseContext.applicationContext.registerComponentCallbacks(callback)
    override fun unregisterComponentCallbacks(callback: ComponentCallbacks) = baseContext.applicationContext.unregisterComponentCallbacks(callback)

    companion object {
        fun open(host: Context, archive: String): Context {
            val manager: PackageManager = host.packageManager
            val application = manager.getPackageArchiveInfo(archive, 0)?.applicationInfo ?: error("$archive is not an APK")
            application.sourceDir = archive
            application.publicSourceDir = archive
            return ArchiveContext(host, manager.getResourcesForApplication(application))
        }
    }
}
