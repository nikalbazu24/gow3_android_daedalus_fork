package com.gow3.android

import com.gow3.android.data.ThorBenchmark
import com.gow3.android.data.LogArchive
import org.junit.Assert.*
import org.junit.Test
import java.io.File
import java.nio.file.Files
import java.util.zip.ZipFile

class ThorBenchmarkTest {
    private val sample = sequenceOf(
        "UB2_GAME_START started_ms=123 mode=game",
        "Frame stats: 60.2 FPS, worst frame 19.6 ms (vblank 60 Hz); 0 shader/pipeline compiles, 0.0 ms; GPU thread 760.20 us/draw, 3 draws/frame",
        "Frame stats: 39.0 FPS, worst frame 150.1 ms (vblank 60 Hz); 2 shader/pipeline compiles, 12.7 ms; 730 draws/frame",
        "UB2_GPU_SAMPLE source=kgsl busy_pct=99.7 busy=997 total=1000 clock_hz=680000000",
        "UB2_GAME_EXIT code=0 started_ms=123"
    )
    @Test fun parseRealLogFormat() {
        val r = ThorBenchmark.parse(sample)
        assertEquals(49.6, r.averageFps!!, 0.001)
        assertEquals(150.1, r.worstFrame!!, 0.001)
        assertEquals(99.7, r.peakGpu!!, 0.001)
        assertEquals(2, r.compiles!!)
        assertEquals("123", r.sessionId)
        assertEquals(0, r.exitCode!!)
        assertTrue(r.frameCsv().contains("2,39.0,150.1,2,12.7,730"))
    }
    @Test fun noDataIsNotZero() {
        val r = ThorBenchmark.parse(sequenceOf("unrelated line"))
        assertNull(r.averageFps)
        assertNull(r.peakGpu)
        assertNull(r.compiles)
    }
    @Test fun exportKeepsRawAndAddsReports() {
        val root = Files.createTempDirectory("thor-test").toFile()
        try {
            val logs = File(root,"logs").apply { mkdirs() }
            val raw = File(logs,"android-game.log")
            raw.writeText(sample.joinToString("\n"))
            val zip = File(root,"test.zip")
            LogArchive.pack(logs,zip,diagnostics = true)
            ZipFile(zip).use {
                assertNotNull(it.getEntry("logs/android-game.log"))
                assertNotNull(it.getEntry("diagnostics/frames.csv"))
                assertNotNull(it.getEntry("diagnostics/gpu.csv"))
                assertNotNull(it.getEntry("diagnostics/summary.txt"))
            }
            assertEquals(sample.joinToString("\n"), raw.readText())
        } finally { root.deleteRecursively() }
    }
}
