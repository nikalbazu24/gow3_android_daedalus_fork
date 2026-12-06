package ro.cobrabm.fexdroid;

import android.content.Context;
import android.content.SharedPreferences;
import android.os.SystemClock;
import com.gow3.android.BuildConfig;
import java.io.*;
import java.util.Map;
import java.util.function.IntConsumer;

/** Launcher-owned AOT preparation. Evidence survives runtime replacement. */
public final class Arm64Preparation {
    private final Context context;
    private volatile boolean cancelled;
    private Process process;
    public Arm64Preparation(Context context) { this.context=context.getApplicationContext(); }

    public synchronized void cancel() {
        cancelled=true;
        if (process!=null) process.destroyForcibly();
    }

    public int run(IntConsumer progress) throws Exception {
        File files=context.getFilesDir();
        File evidence=new File(files,"thor-diagnostics");
        if (!evidence.isDirectory() && !evidence.mkdirs())
            throw new IOException("Cannot create AOT diagnostic directory");
        File latest=new File(evidence,"arm64-prepare.log");
        File previous=new File(evidence,"arm64-prepare.previous.log");
        if (latest.isFile()) java.nio.file.Files.copy(latest.toPath(),previous.toPath(),
            java.nio.file.StandardCopyOption.REPLACE_EXISTING);
        long start=SystemClock.elapsedRealtime();
        String stage="runtime-install";
        try (PrintWriter trace=new PrintWriter(new FileOutputStream(latest))) {
            trace.println("THOR_AOT_START version="+BuildConfig.VERSION_NAME+" commit="+BuildConfig.THOR_COMMIT+
                " package="+context.getPackageName()+" free_bytes="+files.getUsableSpace());
            trace.flush();
            try {
                RuntimeInstaller.ensure(context,files,message -> { trace.println("THOR_INSTALL "+message); trace.flush(); });
                trace.println("THOR_AOT_STAGE runtime-installed elapsed_ms="+(SystemClock.elapsedRealtime()-start));
                if (cancelled) { trace.println("THOR_AOT_CANCELLED"); return 5; }
                stage="game-access";
                SharedPreferences prefs=context.getSharedPreferences("gow3",Context.MODE_PRIVATE);
                String game=prefs.getString("game_dir",null), update=prefs.getString("update_dir",null);
                if (game==null || game.isEmpty()) throw new IOException("Game folder is not configured");
                File eboot=new File(game,"eboot.bin");
                trace.println("THOR_AOT_INPUT eboot_exists="+eboot.isFile()+" readable="+eboot.canRead()+
                    " update_selected="+(update!=null && !update.isEmpty()));
                // Opening is the actual permission check; File.canRead alone is insufficient on SD storage.
                try (FileInputStream input=new FileInputStream(eboot)) {
                    if (input.read()<0) throw new IOException("Game executable is empty");
                }
                File base=new File(files,"gow3port"), logs=new File(base,"logs");
                if (!logs.isDirectory() && !logs.mkdirs()) throw new IOException("Cannot create runtime logs");
                stage="process-start";
                ProcessBuilder builder=new ProcessBuilder("/system/bin/sh",
                    new File(base,"run-bionic.sh").getAbsolutePath(),"aot-compile");
                builder.redirectErrorStream(true);
                Map<String,String> env=builder.environment();
                env.clear(); env.put("PATH","/system/bin");
                env.put("FXD_FILES",files.getAbsolutePath());
                env.put("FXD_ROOT",new File(files,"rootfs").getAbsolutePath());
                env.put("GOW3_GAME_DIR",game);
                if (update!=null && !update.isEmpty()) env.put("GOW3_PATCH_DIR",update);
                env.put("GOW3_LANGUAGE",UiText.gameLanguage(context));
                if (GpuDriverManager.useMaliRuntime(context)) GpuDriverManager.configureEnvironment(context,env);
                final Process child;
                synchronized(this) {
                    if (cancelled) { trace.println("THOR_AOT_CANCELLED"); return 5; }
                    process=child=builder.start();
                }
                stage="runner";
                Arm64Progress meter=new Arm64Progress(); boolean validated=false;
                try (BufferedReader reader=new BufferedReader(new InputStreamReader(child.getInputStream()));
                     PrintWriter out=new PrintWriter(new FileOutputStream(new File(logs,"arm64-compile.log")))) {
                    String line;
                    while ((line=reader.readLine())!=null) {
                        out.println(line); out.flush(); trace.println(line); trace.flush();
                        int value=meter.update(line);
                        if (value>=0 && !cancelled) progress.accept(value);
                        if (line.startsWith("AOT: validated ARM64 cache ")) validated=true;
                    }
                    int code=child.waitFor();
                    String result="UB2_AOT_EXIT code="+code+" validated="+validated+" cancelled="+cancelled+
                        " elapsed_ms="+(SystemClock.elapsedRealtime()-start);
                    out.println(result); trace.println(result);
                    if (cancelled) return 5;
                    // Neither a zero exit nor a progress value substitutes for validated cache evidence.
                    if (code==0 && validated) { progress.accept(100); return 0; }
                    return code==6 ? 6 : 5;
                } finally {
                    synchronized(this) {
                        if (child.isAlive()) child.destroyForcibly();
                        if (process==child) process=null;
                    }
                }
            } catch (Exception error) {
                trace.println("THOR_AOT_EXCEPTION stage="+stage+" type="+error.getClass().getName()+
                    " elapsed_ms="+(SystemClock.elapsedRealtime()-start));
                error.printStackTrace(trace);
                throw error;
            } finally { trace.flush(); }
        }
    }
}
