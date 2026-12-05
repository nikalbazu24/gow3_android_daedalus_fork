package com.gow3.android.data

import java.io.File
import java.util.Locale

internal object ThorBenchmark {
    private val frame = Regex("""Frame stats:\s*([\d.]+) FPS,\s*worst frame ([\d.]+) ms.*?;\s*(\d+) shader/pipeline compiles,\s*([\d.]+) ms""")
    private val gpu = Regex("""UB2_GPU_SAMPLE source=(\S+) busy_pct=([\d.]+).*?clock_hz=(\d+)""")
    private val draws = Regex("""(\d+) draws/frame""")
    private val session = Regex("""UB2_GAME_START started_ms=(\d+)""")
    private val exit = Regex("""UB2_GAME_EXIT code=(-?\d+)""")
    private const val MAX_LINES = 250000

    data class Frame(val fps: Double, val worst: Double, val compiles: Int, val compileMs: Double, val draws: Int?)
    data class Gpu(val busy: Double, val clock: Long)
    data class Report(val frames: List<Frame>, val gpu: List<Gpu>, val sessionId: String?, val exitCode: Int?) {
        val averageFps: Double? get() = frames.takeIf { it.isNotEmpty() }?.map { it.fps }?.average()
        val worstFrame: Double? get() = frames.maxOfOrNull { it.worst }
        val peakGpu: Double? get() = gpu.maxOfOrNull { it.busy }
        val compiles: Int? get() = if (frames.isEmpty()) null else frames.sumOf { it.compiles }

        fun frameCsv(): String = buildString {
            appendLine("interval_index,fps,worst_frame_ms,shader_pipeline_compiles,compile_ms,draws_per_frame")
            frames.forEachIndexed { i, f -> appendLine("${i+1},${f.fps},${f.worst},${f.compiles},${f.compileMs},${f.draws ?: ""}") }
        }
        fun gpuCsv(): String = buildString {
            appendLine("sample_index,busy_pct,clock_hz")
            gpu.forEachIndexed { i, g -> appendLine("${i+1},${g.busy},${g.clock}") }
        }
        fun summary(): String = buildString {
            appendLine("THOR PERFORMANCE EDITION — session summary")
            appendLine("session_started_ms=${sessionId ?: "unavailable"}")
            appendLine("frame_intervals=${frames.size}")
            appendLine("mean_interval_fps=${averageFps ?: "unavailable"}")
            appendLine("worst_reported_frame_ms=${worstFrame ?: "unavailable"}")
            appendLine("gpu_samples=${gpu.size}")
            appendLine("peak_gpu_busy_pct=${peakGpu ?: "unavailable"}")
            appendLine("shader_pipeline_compiles=${compiles ?: "unavailable"}")
            appendLine("exit_code=${exitCode ?: "unavailable"}")
            appendLine("FPS is an unweighted mean of intervals, including menus/video; not gameplay-only or 1% lows.")
            appendLine("GPU and frame samples are independent, not aligned. Device CSV reports battery temperature, not SoC temperature.")
            appendLine("Missing values are unavailable, never zero by assumption. No fan or per-core data inferred.")
            appendLine("Raw logs are retained. Derived reports read at export time; export after closing game.")
        }
    }

    fun parse(lines: Sequence<String>): Report {
        val frames = mutableListOf<Frame>()
        val gpuSamples = mutableListOf<Gpu>()
        var id: String? = null
        var code: Int? = null
        for (line in lines.take(MAX_LINES)) {
            session.find(line)?.let { id = it.groupValues[1]; frames.clear(); gpuSamples.clear(); code = null }
            frame.find(line)?.let {
                val v = it.groupValues
                val fps = v[1].toDoubleOrNull()
                val worst = v[2].toDoubleOrNull()
                val count = v[3].toIntOrNull()
                val ms = v[4].toDoubleOrNull()
                if (fps != null && worst != null && count != null && ms != null)
                    frames += Frame(fps, worst, count, ms, draws.find(line)?.groupValues?.get(1)?.toIntOrNull())
            }
            gpu.find(line)?.let {
                val b = it.groupValues[2].toDoubleOrNull()
                val c = it.groupValues[3].toLongOrNull()
                if (b != null && b in 0.0..100.0 && c != null) gpuSamples += Gpu(b, c)
            }
            exit.find(line)?.let { code = it.groupValues[1].toIntOrNull() }
        }
        return Report(frames, gpuSamples, id, code)
    }
    fun read(logs: File): Report {
        val file = File(logs, "android-game.log")
        if (!file.isFile || file.length() > 64L*1024*1024) return parse(emptySequence())
        return file.useLines { parse(it) }
    }
}
