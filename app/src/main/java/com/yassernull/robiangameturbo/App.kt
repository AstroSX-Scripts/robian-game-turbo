package com.yassernull.robiangameturbo

import android.app.Activity
import android.app.Application
import android.content.Context
import android.hardware.display.DisplayManager
import android.os.Build
import android.os.Bundle
import android.util.Log
import android.view.Display
import com.yassernull.robiangameturbo.core.graphics.Msaa
import com.yassernull.robiangameturbo.core.graphics.TextureQuality
import com.yassernull.robiangameturbo.core.graphics.Upscaler
import com.yassernull.robiangameturbo.core.managers.CpuTuning
import com.yassernull.robiangameturbo.core.managers.ShizukuFileProxy
import com.yassernull.robiangameturbo.core.virtual.VirtualCpuInfo
import top.niunaijun.blackbox.BlackBoxCore
import top.niunaijun.blackbox.app.configuration.AppLifecycleCallback
import top.niunaijun.blackbox.app.configuration.ClientConfiguration
import top.niunaijun.blackbox.core.HookSwitch
import top.niunaijun.blackbox.core.IOCore
import top.niunaijun.blackbox.core.NativeCore
import top.niunaijun.blackbox.core.VirtualScreen
import java.io.File
import java.util.Properties

class App : Application() {
    override fun attachBaseContext(base: Context) {
        super.attachBaseContext(base)
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.N) return

        runCatching {
            val core = BlackBoxCore.get()
            val configDirectory = File(base.filesDir, "config")
            core.addAppLifecycleCallback(object : AppLifecycleCallback() {
                override fun beforeCreateApplication(packageName: String, processName: String, context: Context, userId: Int) {
                    if (HookSwitch.isOff(HookSwitch.Part.GAME_SETTINGS)) {
                        // Settings > Game settings off: none of the game's settings (screen, frame
                        // generation, upscaler, textures, MSAA, motion blur, GPU and device spoofing,
                        // cpuinfo) is applied. ARM32 translation stays: without it a 32-bit game cannot run.
                        Log.w(TAG, "Game settings are off in Settings: $packageName starts without them")
                        top.niunaijun.blackbox.core.Arm32Bridge.activate(packageName, context)
                        return
                    }
                    val config = Properties()
                    val file = File(configDirectory, packageName)
                    NativeCore.setVirtualLiveConfig(file.absolutePath)
                    val display = (base.getSystemService(Context.DISPLAY_SERVICE) as? DisplayManager)
                        ?.getDisplay(Display.DEFAULT_DISPLAY)
                    NativeCore.setVirtualDisplayMaxRefreshRate(
                        display?.supportedModes?.maxOfOrNull { it.refreshRate } ?: 0f,
                    )
                    if (file.isFile) file.inputStream().use(config::load)
                    VirtualScreen.configure(
                        config.getProperty("SCREEN_RESOLUTION", ""),
                        config.getProperty("SCREEN_FPS", ""),
                        config.getProperty("SCREEN_DPI", ""),
                        config.getProperty("VIRTUAL_FRAMEGEN_X2", "false").toBoolean(),
                        config.getProperty("VIRTUAL_FRAMEGEN_LEVEL", "2").toIntOrNull() ?: 2,
                    )
                    NativeCore.setVirtualUpscaler(Upscaler.mode(config.getProperty(Upscaler.KEY)))
                    NativeCore.setVirtualTextureSettings(
                        TextureQuality.lodBias(config.getProperty(TextureQuality.LOD_BIAS_KEY)),
                        TextureQuality.filtering(config.getProperty(TextureQuality.FILTERING_KEY)),
                        TextureQuality.anisotropy(config.getProperty(TextureQuality.ANISOTROPY_KEY)),
                    )
                    NativeCore.setVirtualMsaa(Msaa.samples(config.getProperty(Msaa.KEY)))
                    VirtualScreen.configureRenderer()
                    NativeCore.setVirtualMotionBlurSettings(
                        config.getProperty("VIRTUAL_MOTION_BLUR_STRENGTH", "4").toFloatOrNull() ?: 4f,
                        config.getProperty("VIRTUAL_MOTION_BLUR_EXPOSURE_MS", "16.667").toFloatOrNull() ?: 16.667f,
                        config.getProperty("VIRTUAL_MOTION_BLUR_HISTORY_SCALE", "1").toIntOrNull() ?: 1,
                        config.getProperty("VIRTUAL_MOTION_BLUR_TIMEOUT_MS", "150").toIntOrNull() ?: 150,
                        config.getProperty("VIRTUAL_MOTION_BLUR_MEMORY_MB", "128").toIntOrNull() ?: 128,
                        config.getProperty("VIRTUAL_MOTION_BLUR_DEBUG", "false").toBoolean(),
                        config.getProperty("VIRTUAL_MOTION_BLUR_LOG", "false").toBoolean(),
                    )
                    NativeCore.setVirtualMotionBlur(config.getProperty("VIRTUAL_MOTION_BLUR", "false").toBoolean())
                    VirtualScreen.applyResources(context)
                    val gpuKeys = listOf("GPU_NAME", "GPU_VENDOR", "GPU_TYPE", "VENDOR_ID", "DEVICE_ID", "OPENGL_ES_VERSION", "VULKAN_VERSION", "GLSL_VERSION", "EGL_VERSION", "DRIVER_VERSION", "DRIVER_NAME", "DRIVER_INFO")
                    NativeCore.setVirtualGpuConfig(gpuKeys.toTypedArray(), gpuKeys.map { config.getProperty(it, "") }.toTypedArray())
                    val deviceKeys = config.stringPropertyNames().filter { it.startsWith("prop>ro.product.") || it == "prop>ro.soc.model" || it == "prop>ro.soc.manufacturer" }.sorted()
                    NativeCore.setVirtualDeviceProperties(
                        deviceKeys.map { it.removePrefix("prop>") }.toTypedArray(),
                        deviceKeys.map { config.getProperty(it) }.toTypedArray(),
                    )
                    val cpuInfo = File(configDirectory, "cpuinfo_$packageName")
                    if (!config.getProperty("prop>ro.soc.model").isNullOrBlank() && cpuInfo.isFile && cpuInfo.length() > 0) {
                        VirtualCpuInfo.prepare(cpuInfo)?.let { IOCore.get().addRedirect("/proc/cpuinfo", it.absolutePath) }
                    }
                    top.niunaijun.blackbox.core.Arm32Bridge.activate(packageName, context)
                }

                override fun beforeApplicationOnCreate(packageName: String, processName: String, application: Application, userId: Int) {
                    if (HookSwitch.isOff(HookSwitch.Part.GAME_SETTINGS)) return
                    application.registerActivityLifecycleCallbacks(object : Application.ActivityLifecycleCallbacks {
                        override fun onActivityPreCreated(activity: Activity, state: Bundle?) {
                            VirtualScreen.applyResources(activity)
                            VirtualScreen.applyWindow(activity)
                        }
                        override fun onActivityPreResumed(activity: Activity) {
                            VirtualScreen.applyResources(activity)
                        }
                        override fun onActivityCreated(activity: Activity, state: Bundle?) {
                            VirtualScreen.applyResources(activity)
                        }
                        override fun onActivityResumed(activity: Activity) {
                            VirtualScreen.applyResources(activity)
                            VirtualScreen.applyWindow(activity)
                        }
                        override fun onActivityStarted(activity: Activity) {}
                        override fun onActivityPaused(activity: Activity) {}
                        override fun onActivityStopped(activity: Activity) {}
                        override fun onActivitySaveInstanceState(activity: Activity, state: Bundle) {}
                        override fun onActivityDestroyed(activity: Activity) {}
                    })
                }
            })
            core.onBeforeMainApplicationAttach(this, base)
            core.doAttachBaseContext(
                base,
                object : ClientConfiguration() {
                    override fun getHostPackageName(): String = base.packageName

                    // The bundled launcher screen can remain visible when Android blocks
                    // the virtual activity transition. Start the virtual activity directly.
                    override fun isEnableLauncherActivity(): Boolean = false
                },
            )
            core.onAfterMainApplicationAttach(this, base)
        }.onFailure { Log.e(TAG, "Could not initialize virtual environment", it) }
    }

    override fun onCreate() {
        super.onCreate()
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.N) return
        runCatching { BlackBoxCore.get().doCreate() }
            .onFailure { Log.e(TAG, "Could not start virtual environment services", it) }
        if (BlackBoxCore.get().isMainProcess()) {
            // Left changed when this app was killed during a game.
            Thread({ CpuTuning.restore(this) }, "cpu-restore").start()
            runCatching { ShizukuFileProxy.init(this) }
                .onFailure { Log.w(TAG, "Could not initialize Shizuku file proxy", it) }
        }
    }

    private companion object {
        const val TAG = "RobianGameTurbo"
    }
}
