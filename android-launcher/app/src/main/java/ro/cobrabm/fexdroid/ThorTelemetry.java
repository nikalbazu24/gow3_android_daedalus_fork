package ro.cobrabm.fexdroid;

import android.app.ActivityManager;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.os.BatteryManager;
import android.os.Build;
import android.os.PowerManager;
import android.os.SystemClock;
import android.util.Log;
import java.io.File;
import java.io.FileOutputStream;
import java.io.PrintWriter;

/** Read-only, low-frequency device telemetry. No root, polling sysfs, or network. */
final class ThorTelemetry {
    private static final long PERIOD_MS = 2000L;
    private static final int MAX_SAMPLES = 3600; // two hours
    private ThorTelemetry() {}

    static void start(Context context, File logs, Process process, long started) {
        if (!logs.isDirectory() && !logs.mkdirs()) return;
        // Snapshot before sampling so later settings edits cannot rewrite test conditions.
        try {
            org.json.JSONObject metadata=new org.json.JSONObject();
            metadata.put("schema",1);
            metadata.put("session_started_ms",started);
            metadata.put("version",com.gow3.android.BuildConfig.VERSION_NAME);
            metadata.put("commit",com.gow3.android.BuildConfig.THOR_COMMIT);
            metadata.put("package",context.getPackageName());
            metadata.put("driver_selection",GpuDriverManager.selected(context));
            metadata.put("game_language",UiText.gameLanguage(context));
            metadata.put("screen_width_px",context.getResources().getDisplayMetrics().widthPixels);
            metadata.put("screen_height_px",context.getResources().getDisplayMetrics().heightPixels);
            metadata.put("note","Configuration at launch; actual driver/resolution and live changes must be checked in runtime logs");
            org.json.JSONObject settings=new org.json.JSONObject();
            File config=new File(logs.getParentFile(),"gow3.ini");
            if (config.isFile()) for (String line:java.nio.file.Files.readAllLines(config.toPath())) {
                int separator=line.indexOf('=');
                if(separator<=0) continue;
                String key=line.substring(0,separator).trim(),value=line.substring(separator+1).trim();
                if(key.matches("[a-zA-Z0-9_]+") && value.matches("[a-zA-Z0-9_.+-]{0,64}")) settings.put(key,value);
            }
            metadata.put("settings",settings);
            java.nio.file.Files.write(new File(logs,"thor-session-"+started+".json").toPath(),
                metadata.toString(2).getBytes(java.nio.charset.StandardCharsets.UTF_8));
        } catch (Exception error) { Log.w("ThorTelemetry","Session snapshot unavailable",error); }
        Thread worker = new Thread(() -> sample(context, logs, process, started), "Thor-telemetry");
        worker.setDaemon(true);
        worker.start();
    }

    private static void sample(Context context, File logs, Process process, long started) {
        android.os.Process.setThreadPriority(android.os.Process.THREAD_PRIORITY_BACKGROUND);
        final BatteryManager battery = (BatteryManager) context.getSystemService(Context.BATTERY_SERVICE);
        final PowerManager power = (PowerManager) context.getSystemService(Context.POWER_SERVICE);
        final ActivityManager memory = (ActivityManager) context.getSystemService(Context.ACTIVITY_SERVICE);
        final long first = SystemClock.elapsedRealtime();
        final File target = new File(logs, "thor-device-" + started + ".csv");
        try (PrintWriter out = new PrintWriter(new FileOutputStream(target))) {
            out.println("session_started_ms,wall_time_ms,elapsed_ms,battery_pct,battery_temp_c,battery_current_ua,battery_voltage_mv,android_thermal_status,system_available_ram_bytes,system_total_ram_bytes");
            for (int n=0; n<MAX_SAMPLES && process.isAlive(); n++) {
                Intent state = context.registerReceiver(null, new IntentFilter(Intent.ACTION_BATTERY_CHANGED));
                int level = state == null ? -1 : state.getIntExtra(BatteryManager.EXTRA_LEVEL, -1);
                int scale = state == null ? -1 : state.getIntExtra(BatteryManager.EXTRA_SCALE, -1);
                int temp = state == null ? Integer.MIN_VALUE : state.getIntExtra(BatteryManager.EXTRA_TEMPERATURE, Integer.MIN_VALUE);
                int voltage = state == null ? -1 : state.getIntExtra(BatteryManager.EXTRA_VOLTAGE, -1);
                int current = battery == null ? Integer.MIN_VALUE : battery.getIntProperty(BatteryManager.BATTERY_PROPERTY_CURRENT_NOW);
                String thermal = Build.VERSION.SDK_INT >= 29 && power != null ? Integer.toString(power.getCurrentThermalStatus()) : "";
                ActivityManager.MemoryInfo info = new ActivityManager.MemoryInfo();
                if (memory != null) memory.getMemoryInfo(info);
                out.println(started + "," + System.currentTimeMillis() + "," +
                    (SystemClock.elapsedRealtime()-first) + "," +
                    (level >= 0 && scale > 0 ? Double.toString(100.0*level/scale) : "") + "," +
                    (temp == Integer.MIN_VALUE ? "" : Double.toString(temp/10.0)) + "," +
                    (current == Integer.MIN_VALUE ? "" : Integer.toString(current)) + "," +
                    (voltage > 0 ? Integer.toString(voltage) : "") + "," + thermal + "," +
                    (memory == null ? "" : Long.toString(info.availMem)) + "," +
                    (memory == null ? "" : Long.toString(info.totalMem)));
                out.flush();
                if (out.checkError()) break;
                Thread.sleep(PERIOD_MS);
            }
        } catch (InterruptedException ignored) {
            Thread.currentThread().interrupt();
        } catch (Exception error) {
            Log.w("ThorTelemetry", "Device metrics unavailable", error);
        }
    }
}
