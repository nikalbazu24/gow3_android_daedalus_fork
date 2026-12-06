package com.gow3.android.data

import android.content.Context
import android.os.Build
import com.gow3.android.BuildConfig
import org.json.JSONObject
import ro.cobrabm.fexdroid.GpuDriverManager
import java.io.File

/** Explicit diagnostic allowlist: no serial, account, Android ID, saves or game bytes. */
internal object ThorDiagnostics {
    fun snapshot(context: Context): Map<String, String> {
        val files = context.filesDir
        val port = File(files, "gow3port")
        val metadata = JSONObject().apply {
            put("schema", 1)
            put("captured_at_ms", System.currentTimeMillis())
            put("package", context.packageName)
            put("version", BuildConfig.VERSION_NAME)
            put("version_code", BuildConfig.VERSION_CODE)
            put("commit", BuildConfig.THOR_COMMIT)
            put("runtime_baseline", "official-3.0.0-exact-native-bytes")
            put("manufacturer", Build.MANUFACTURER)
            put("model", Build.MODEL)
            put("android_sdk", Build.VERSION.SDK_INT)
            put("abis", Build.SUPPORTED_ABIS.joinToString(","))
            put("driver_selection", GpuDriverManager.selected(context))
            put("runtime_route", if (GpuDriverManager.useMaliRuntime(context)) "mali" else "snapdragon")
            put("app_language", LanguageManager.read(context))
            put("game_language", context.getSharedPreferences("gow3", Context.MODE_PRIVATE).getString("game_language", "1"))
            put("free_private_storage_bytes", files.usableSpace)
            put("frame_data", "session intervals; not raw frametimes; percentiles unavailable")
            put("cpu_frequency", JSONObject.NULL)
            put("soc_temperature", JSONObject.NULL)
            put("graphics_memory_bytes", JSONObject.NULL)
            put("battery_power_note", "current/voltage reflect the whole device, not application power")
        }
        val config = JSONObject()
        // Scalar configuration only; paths and arbitrary text are not required for comparison.
        Gow3Ini.read(File(port,"gow3.ini")).forEach { (key,value) ->
            if (key.matches(Regex("[a-zA-Z0-9_]+")) && value.matches(Regex("[a-zA-Z0-9_.+-]{0,64}"))) config.put(key,value)
        }
        val result = mutableMapOf("diagnostics/device.json" to metadata.toString(2),
            "diagnostics/config.json" to config.toString(2))
        for (name in listOf("arm64-prepare.log", "arm64-prepare.previous.log")) {
            val file=File(files,"thor-diagnostics/$name")
            if (file.isFile && !java.nio.file.Files.isSymbolicLink(file.toPath()))
                result["diagnostics/$name"] = file.readText()
        }
        return result
    }
}
