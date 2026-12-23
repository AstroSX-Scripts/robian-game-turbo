// Settings of the frame generation test screen and the profile text they become
package com.yassernull.nullgameturbo.core

import top.niunaijun.blackbox.core.NativeCore

const val TEST_FPS_MAX = 125
const val TEST_FPS_DEFAULT = 60
const val TEST_SCENE_BLACK_HOLE = 0
const val TEST_SCENE_SQUARES = 1
const val TEST_SCENE_LOOK_AROUND = 2

data class FrameGenTestSettings(
    val fps: Int = TEST_FPS_DEFAULT,
    val cpuLoad: Int = 0,
    val enabled: Boolean = false,
    val level: Int = 2,
    val gameFirst: Boolean = false,
    val hardwareMotion: Boolean = false,
    val force: Boolean = false,
    val capPosition: Int = 0,
    val blending: Boolean = false,
    val shutter: Int = FrameBlending.DEFAULT_SHUTTER,
    val cameraModel: Boolean = true,
    val cameraEdge: Boolean = true,
    val median: Boolean = true,
    val localHold: Boolean = true,
    val realTime: Boolean = false,
    val oneSided: Boolean = true,
    val gpuWait: Boolean = false,
    val scene: Int = TEST_SCENE_BLACK_HOLE,
    val followFinger: Boolean = false,
) {
    fun configText(capValue: String): String = buildString {
        appendLine("VIRTUAL_FPS_OVERLAY=true")
        appendLine("VIRTUAL_FRAMEGEN_X2=$enabled")
        appendLine("VIRTUAL_FRAMEGEN_LEVEL=$level")
        appendLine("VIRTUAL_FRAMEGEN_MODE=${if (gameFirst) "gamefirst" else "quality"}")
        appendLine("VIRTUAL_FRAMEGEN_HW_MOTION=$hardwareMotion")
        appendLine("VIRTUAL_FRAMEGEN_FORCE=$force")
        appendLine("VIRTUAL_FRAMEGEN_MAX_FPS=$capValue")
        appendLine("VIRTUAL_FRAME_BLENDING=$blending")
        appendLine("VIRTUAL_FRAME_BLENDING_SHUTTER=$shutter")
        appendLine("VIRTUAL_FRAMEGEN_CAMERA_MODEL=$cameraModel")
        appendLine("VIRTUAL_FRAMEGEN_CAMERA_EDGE=$cameraEdge")
        appendLine("VIRTUAL_FRAMEGEN_MEDIAN=$median")
        appendLine("VIRTUAL_FRAMEGEN_LOCAL_HOLD=$localHold")
        appendLine("VIRTUAL_FRAMEGEN_REAL_TIME=$realTime")
        appendLine("VIRTUAL_FRAMEGEN_ONE_SIDED=$oneSided")
        appendLine("VIRTUAL_FRAMEGEN_GPU_WAIT=$gpuWait")
    }
}

object FrameGenTest {
    fun apply(settings: FrameGenTestSettings, capValue: String) {
        NativeCore.applyVirtualConfig(settings.configText(capValue))
        NativeCore.setVirtualTestScene(settings.scene)
        NativeCore.setVirtualTestFollowFinger(settings.followFinger)
        NativeCore.setVirtualTestLoad(if (settings.fps >= TEST_FPS_MAX) 0 else settings.fps, settings.cpuLoad)
    }
}
