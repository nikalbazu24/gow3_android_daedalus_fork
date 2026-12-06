package com.gow3.android.feature.diagnostics

import android.widget.Toast
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Button
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.Text
import androidx.compose.runtime.*
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.gow3.android.R
import com.gow3.android.data.LogManager
import com.gow3.android.data.LogResult
import com.gow3.android.data.ThorBenchmark
import com.gow3.android.ui.components.LauncherColors
import com.gow3.android.ui.components.ScreenColumn
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext
import java.util.Locale

@Composable
internal fun ThorDiagnosticsScreen(logs: LogManager) {
    val context = LocalContext.current
    var refresh by remember { mutableIntStateOf(0) }
    var report by remember { mutableStateOf<ThorBenchmark.Report?>(null) }
    var error by remember { mutableStateOf(false) }
    var exporting by remember { mutableStateOf(false) }
    LaunchedEffect(refresh) {
        error = false
        report = null
        try { report = withContext(Dispatchers.IO) { ThorBenchmark.read(logs.logsDir()) } }
        catch (e: java.io.IOException) { error = true }
    }
    fun metric(v: Double?, suffix: String): String = v?.let { String.format(Locale.US, "%.1f%s", it, suffix) } ?: "—"
    ScreenColumn {
        Text("THOR / COMMAND CENTER", color = LauncherColors.telemetry, fontSize = 12.sp, fontWeight = FontWeight.Bold, letterSpacing = 2.sp)
        Text(stringResource(R.string.thor_diagnostics_title), color = LauncherColors.textPrimary, fontFamily = FontFamily.Serif, fontSize = 27.sp, fontWeight = FontWeight.Bold)
        Text(stringResource(R.string.thor_diagnostics_description), color = LauncherColors.textMuted, fontSize = 13.sp)
        Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            Metric(stringResource(R.string.thor_mean_fps), metric(report?.averageFps, " FPS"), Modifier.weight(1f))
            Metric(stringResource(R.string.thor_peak_gpu), metric(report?.peakGpu, "%"), Modifier.weight(1f))
        }
        Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            Metric(stringResource(R.string.thor_worst_frame), metric(report?.worstFrame, " ms"), Modifier.weight(1f))
            Metric(stringResource(R.string.thor_compiles), report?.compiles?.toString() ?: "—", Modifier.weight(1f))
        }
        Text(stringResource(R.string.thor_samples, report?.frames?.size ?: 0, report?.gpu?.size ?: 0), color = LauncherColors.textMuted, fontSize = 12.sp)
        Text(stringResource(R.string.thor_session_metrics), color=LauncherColors.gold, fontSize=12.sp)
        val intervals=report?.frames.orEmpty()
        if (intervals.size>1) {
            Text(stringResource(R.string.thor_graph_label),color=LauncherColors.textMuted,fontSize=12.sp)
            val values=intervals.takeLast(120).map { it.fps.toFloat() }
            val maximum=(values.maxOrNull() ?: 1f).coerceAtLeast(1f)
            androidx.compose.foundation.Canvas(Modifier.fillMaxWidth().height(100.dp)
                .background(LauncherColors.surface,RoundedCornerShape(10.dp)).padding(8.dp)) {
                val path=androidx.compose.ui.graphics.Path()
                values.forEachIndexed { index,value ->
                    val x=size.width*index/(values.size-1)
                    val y=size.height*(1-value/maximum)
                    if(index==0) path.moveTo(x,y) else path.lineTo(x,y)
                }
                drawPath(path,LauncherColors.gold,style=androidx.compose.ui.graphics.drawscope.Stroke(width=2.dp.toPx()))
            }
            Text("0–${String.format(Locale.US,"%.1f",maximum)} FPS · ${values.size}",color=LauncherColors.textMuted,fontSize=12.sp)
        }
        Text(stringResource(R.string.thor_metrics_limits),color=LauncherColors.textMuted,fontSize=12.sp)
        if (error) Text(stringResource(R.string.thor_read_error), color = LauncherColors.gold)
        Text(stringResource(R.string.thor_sensor_note), color = LauncherColors.textMuted, fontSize = 12.sp)
        Button(enabled = !exporting, onClick = {
            exporting = true
            logs.launchExport { result ->
                exporting = false
                when (result) {
                    is LogResult.Success -> Toast.makeText(context, result.message, Toast.LENGTH_SHORT).show()
                    is LogResult.Failed -> Toast.makeText(context, result.message, Toast.LENGTH_LONG).show()
                    LogResult.Cancelled -> Unit
                }
            }
        }, modifier = Modifier.fillMaxWidth()) { Text(stringResource(R.string.thor_export)) }
        OutlinedButton(onClick = { refresh++ }, modifier = Modifier.fillMaxWidth()) { Text(stringResource(R.string.thor_refresh)) }
        Text(stringResource(R.string.thor_export_note), color = LauncherColors.textMuted, fontSize = 12.sp)
    }
}

@Composable
private fun Metric(label: String, value: String, modifier: Modifier) {
    Column(modifier.background(LauncherColors.surface, RoundedCornerShape(10.dp))
        .border(1.dp, LauncherColors.gold.copy(alpha = 0.35f), RoundedCornerShape(10.dp))
        .padding(12.dp), verticalArrangement = Arrangement.spacedBy(4.dp)) {
        Text(label, color = LauncherColors.textMuted, fontSize = 12.sp)
        Text(value, color = LauncherColors.telemetry, fontSize = 23.sp, fontWeight = FontWeight.Bold)
    }
}
