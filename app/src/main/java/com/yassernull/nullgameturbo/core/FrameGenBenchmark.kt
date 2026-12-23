// Benchmark of the test screen: every option at several CPU loads, five seconds each
package com.yassernull.nullgameturbo.core

import com.yassernull.nullgameturbo.R
import kotlinx.coroutines.delay
import top.niunaijun.blackbox.core.NativeCore

class BenchmarkVariant(
    val label: Int?,
    val on: Boolean?,
    val transform: (FrameGenTestSettings) -> FrameGenTestSettings,
)

class BenchmarkRun(val variant: BenchmarkVariant, val load: Int, val outputFps: Float, val realFps: Float)

object FrameGenBenchmark {
    val loads = listOf(0, 50, 100)

    private const val WARM_UP_MS = 2000L
    private const val SAMPLES = 3
    private const val SAMPLE_MS = 1000L

    val variants = listOf(
        BenchmarkVariant(null, null) { it.copy(enabled = false) },
        BenchmarkVariant(null, null) { it.copy(enabled = true) },
        BenchmarkVariant(R.string.frame_generation_mode_game_first, true) { it.copy(enabled = true, gameFirst = true) },
        BenchmarkVariant(R.string.frame_generation_hw_motion, true) { it.copy(enabled = true, hardwareMotion = true) },
        BenchmarkVariant(R.string.frame_generation_force, true) { it.copy(enabled = true, force = true) },
        BenchmarkVariant(R.string.frame_blending_title, true) { it.copy(enabled = true, blending = true) },
        BenchmarkVariant(R.string.frame_test_camera_model, false) { it.copy(enabled = true, cameraModel = false) },
        BenchmarkVariant(R.string.frame_test_camera_edge, false) { it.copy(enabled = true, cameraEdge = false) },
        BenchmarkVariant(R.string.frame_test_median, false) { it.copy(enabled = true, median = false) },
        BenchmarkVariant(R.string.frame_test_local_hold, false) { it.copy(enabled = true, localHold = false) },
        BenchmarkVariant(R.string.frame_test_real_time, true) { it.copy(enabled = true, realTime = true) },
        BenchmarkVariant(R.string.frame_test_one_sided, false) { it.copy(enabled = true, oneSided = false) },
    )

    val total get() = variants.size * loads.size

    suspend fun run(
        base: FrameGenTestSettings,
        apply: (FrameGenTestSettings) -> Unit,
        onProgress: (index: Int, variant: BenchmarkVariant, load: Int) -> Unit,
    ): List<BenchmarkRun> {
        val results = ArrayList<BenchmarkRun>()
        var index = 0
        for (load in loads) {
            for (variant in variants) {
                onProgress(index++, variant, load)
                apply(variant.transform(base.copy(cpuLoad = load, followFinger = false)))
                delay(WARM_UP_MS)
                var output = 0f
                var real = 0f
                repeat(SAMPLES) {
                    delay(SAMPLE_MS)
                    val stats = NativeCore.getVirtualTestStats()
                    if (stats != null && stats.size >= 2) {
                        real += stats[0]
                        output += stats[0] + stats[1]
                    }
                }
                results += BenchmarkRun(variant, load, output / SAMPLES, real / SAMPLES)
            }
        }
        return results
    }

    private fun generates(variant: BenchmarkVariant) = variant.transform(FrameGenTestSettings()).enabled

    private fun averages(results: List<BenchmarkRun>): List<BenchmarkRun> = results.groupBy { it.variant }.map { (variant, runs) ->
        BenchmarkRun(variant, -1, runs.map { it.outputFps }.average().toFloat(), runs.map { it.realFps }.average().toFloat())
    }

    fun average(results: List<BenchmarkRun>): List<BenchmarkRun> = averages(results).filter { generates(it.variant) }.sortedByDescending { it.outputFps }

    fun reference(results: List<BenchmarkRun>): BenchmarkRun? = averages(results).firstOrNull { !generates(it.variant) }
}
