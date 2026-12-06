package ro.cobrabm.fexdroid;

import android.content.Context;
import android.net.Uri;
import android.os.Build;
import com.gow3.android.R;
import org.json.JSONObject;
import java.io.*;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.*;

/** Launcher selection and launch environment for the Bionic ICD/HAL loader. */
public final class GpuDriverManager {
    private GpuDriverManager() {}
    // PanVK Mali support is experimental, matching ducvd89/Bloodborne-Android.
    private static final String PANVK_ZIP="PanVK-android-v3.2-universal-2a9358a.zip";
    private static final String PANVK_SHA256="68d4eccc1442cb0bef08228c90127388e68bf6087898abc492c717b9a06ca61f";
    // Newer Mesa/PanVK driver remains explicitly selectable, but Bachata V3
    // is the automatic baseline for compatible Mali devices.
    private static final String PANVK_NEXT_ZIP="Mesa-PanVK-Android-v26.3.1-795ca7ff.adpkg.zip";
    private static final String PANVK_NEXT_SHA256="0c61ef0cdd5c9314715c4a0cc34a5929dbd727ce7a30545b947577e83600b900";
    // Increment when the default driver generation changes again. The
    // one-time upgrade converts legacy built-in 3.2 choices to "auto",
    // where a driver failure can fall back safely instead of breaking boot.

    // PanVK CSF is NOT compatible with every Mali. Reject older
    // Job-Manager Mali (G52/G57/G76/G77/G78) and unknown GPU variants.
    // Query the actual GLES renderer via a temporary pbuffer so the Android
    // launcher never guesses GPU generation from the phone manufacturer.
    private static String maliRenderer() {
        android.opengl.EGLDisplay d=android.opengl.EGL14.eglGetDisplay(android.opengl.EGL14.EGL_DEFAULT_DISPLAY);
        if (d==android.opengl.EGL14.EGL_NO_DISPLAY) return "";
        int[] version=new int[2];
        if (!android.opengl.EGL14.eglInitialize(d,version,0,version,1)) return "";
        android.opengl.EGLContext ctx=android.opengl.EGL14.EGL_NO_CONTEXT;
        android.opengl.EGLSurface surface=android.opengl.EGL14.EGL_NO_SURFACE;
        try {
            int[] configAttrs={android.opengl.EGL14.EGL_RENDERABLE_TYPE,
                android.opengl.EGL14.EGL_OPENGL_ES2_BIT,
                android.opengl.EGL14.EGL_SURFACE_TYPE,android.opengl.EGL14.EGL_PBUFFER_BIT,
                android.opengl.EGL14.EGL_NONE};
            android.opengl.EGLConfig[] configs=new android.opengl.EGLConfig[1];
            int[] count=new int[1];
            if (!android.opengl.EGL14.eglChooseConfig(d,configAttrs,0,configs,0,1,count,0) ||
                count[0]<1 || configs[0]==null) return "";
            int[] ctxAttrs={android.opengl.EGL14.EGL_CONTEXT_CLIENT_VERSION,2,
                            android.opengl.EGL14.EGL_NONE};
            ctx=android.opengl.EGL14.eglCreateContext(d,configs[0],
                android.opengl.EGL14.EGL_NO_CONTEXT,ctxAttrs,0);
            int[] surfaceAttrs={android.opengl.EGL14.EGL_WIDTH,1,
                                android.opengl.EGL14.EGL_HEIGHT,1,android.opengl.EGL14.EGL_NONE};
            surface=android.opengl.EGL14.eglCreatePbufferSurface(d,configs[0],surfaceAttrs,0);
            if (ctx==android.opengl.EGL14.EGL_NO_CONTEXT ||
                surface==android.opengl.EGL14.EGL_NO_SURFACE ||
                !android.opengl.EGL14.eglMakeCurrent(d,surface,surface,ctx)) return "";
            String name=android.opengl.GLES20.glGetString(android.opengl.GLES20.GL_RENDERER);
            return name==null ? "" : name;
        } catch (RuntimeException ex) {
            return "";
        } finally {
            android.opengl.EGL14.eglMakeCurrent(d,android.opengl.EGL14.EGL_NO_SURFACE,
                android.opengl.EGL14.EGL_NO_SURFACE,android.opengl.EGL14.EGL_NO_CONTEXT);
            if (surface!=android.opengl.EGL14.EGL_NO_SURFACE) android.opengl.EGL14.eglDestroySurface(d,surface);
            if (ctx!=android.opengl.EGL14.EGL_NO_CONTEXT) android.opengl.EGL14.eglDestroyContext(d,ctx);
            android.opengl.EGL14.eglTerminate(d);
        }
    }
    static boolean supportedCsfMali(String renderer) {
        if (renderer==null) return false;
        return java.util.regex.Pattern.compile(
            "(?i).*\\b(?:Mali|Immortalis)[- ]G(?:610|615|620|710|715|720|725|730)(?:\\b|[^0-9].*)")
            .matcher(renderer).matches();
    }
    public static boolean exynosDevice() {
        String hardware=Build.HARDWARE==null ? "" : Build.HARDWARE.toLowerCase(Locale.ROOT);
        String soc=Build.VERSION.SDK_INT>=31 && Build.SOC_MANUFACTURER!=null
            ? Build.SOC_MANUFACTURER.toLowerCase(Locale.ROOT) : "";
        return hardware.contains("exynos") || hardware.startsWith("s5e") || soc.contains("samsung");
    }
    public static boolean adrenoCandidate() {
        if (exynosDevice()) return false;
        String hardware=Build.HARDWARE==null ? "" : Build.HARDWARE.toLowerCase(Locale.ROOT);
        String soc=Build.VERSION.SDK_INT>=31 && Build.SOC_MANUFACTURER!=null
            ? Build.SOC_MANUFACTURER.toLowerCase(Locale.ROOT) : "";
        return new File("/dev/kgsl-3d0").exists() || hardware.equals("qcom") ||
               soc.contains("qualcomm") || soc.equals("qti");
    }
    static boolean supportedPanvkDevice(int api,String hardware,String soc,
                                        boolean kgsl,boolean mali,String renderer) {
        hardware=hardware==null ? "" : hardware.toLowerCase(Locale.ROOT);
        soc=soc==null ? "" : soc.toLowerCase(Locale.ROOT);
        return api>=35 && mali && !kgsl && !hardware.contains("exynos") &&
            !hardware.startsWith("s5e") && !soc.contains("samsung") &&
            !hardware.equals("qcom") && !soc.contains("qualcomm") && !soc.equals("qti") &&
            supportedCsfMali(renderer);
    }
    public static boolean maliCandidate() {
        boolean kgsl=new File("/dev/kgsl-3d0").exists();
        boolean mali=new File("/dev/mali0").exists();
        if (exynosDevice() || Build.VERSION.SDK_INT<35 || kgsl || !mali) return false;
        return supportedPanvkDevice(Build.VERSION.SDK_INT,Build.HARDWARE,
            Build.VERSION.SDK_INT>=31 ? Build.SOC_MANUFACTURER : "",kgsl,mali,maliRenderer());
    }

    /** Graphics defaults follow the device GPU, independent of the selected driver. */
    public static boolean isMaliHardware() {
        if (adrenoCandidate()) return false;
        if (new File("/dev/mali0").exists()) return true;
        String renderer = maliRenderer().toLowerCase(Locale.ROOT);
        return renderer.startsWith("mali") || renderer.startsWith("immortalis");
    }

    public static String automaticDescription(Context context) {
        if (maliCandidate()) return context.getString(R.string.gpu_driver_panvk);
        if (adrenoCandidate()) return context.getString(R.string.gpu_driver_adreno_auto);
        return context.getString(R.string.gpu_driver_system);
    }

    private static DriverArchive.Installed bundledPanvk(Context context, boolean next) throws Exception {
        if (Build.VERSION.SDK_INT<35 || !maliCandidate())
            throw new IOException("PanVK requires Mali and Android 15+");
        final String driverSha=next ? PANVK_NEXT_SHA256 : PANVK_SHA256;
        final String driverZip=next ? PANVK_NEXT_ZIP : PANVK_ZIP;
        try {
            DriverArchive.Installed cached=DriverArchive.read(root(context),driverSha,Build.VERSION.SDK_INT);
            DriverArchive.validateLibrary(cached.library);
            return cached;
        } catch (IOException missingOrDamaged) {
            // Atomic staging in DriverArchive will install the asset below.
            DriverArchive.delete(root(context),driverSha);
        }
        try (InputStream in=context.getAssets().open("drivers/"+driverZip)) {
            DriverArchive.Installed installed=DriverArchive.install(root(context),in,Build.VERSION.SDK_INT,file -> {
                JSONObject json=new JSONObject(new String(Files.readAllBytes(file.toPath()),StandardCharsets.UTF_8));
                if (json.has("schemaVersion") && json.optInt("schemaVersion")!=1)
                    throw new IOException("Unsupported PanVK driver schema");
                int minApi=Math.max(35,json.optInt("minApi",35));
                return new DriverArchive.Metadata(json.optString("name",next ? "PanVK 26.3.1 Mali" : "PanVK 3.2 Mali"),
                                                  json.getString("libraryName"),minApi);
            });
            if (!driverSha.equals(installed.id)) throw new IOException("PanVK zip checksum mismatch");
            return installed;
        }
    }


    private static final String PERF_0_ID="panvk-minegraph8", PERF_0_ZIP="Mesa.26.3.0-panvk.8.zip",
        PERF_0_SHA="e71e23cdd2ddf52f72d7c348b5754df323cd56fbe6e0087b4c5c9b116565be4b", PERF_0_LABEL="MineGraph PanVK 26.3.0 panvk.8";
    private static final String PERF_1_ID="panvk-jim-r10", PERF_1_ZIP="mali-panvk-27.0.0-devel-r10.zip",
        PERF_1_SHA="7e97db4d79d81ec9461d1e0676b62a865561cb56e21c151693aa25ffbe749f1c", PERF_1_LABEL="JimVulkan PanVK Mesa 27 R10";
    private static boolean isPerformancePanvk(String id) {
        return PERF_0_ID.equals(id) || PERF_1_ID.equals(id);
    }
    private static String performanceZip(String id) {
        return PERF_0_ID.equals(id) ? PERF_0_ZIP : PERF_1_ZIP;
    }
    public static String performancePanvkLabel(String id) {
        return PERF_0_ID.equals(id) ? PERF_0_LABEL : PERF_1_LABEL;
    }
    public static boolean hasPerformancePanvk(Context context,String id) {
        if (!isPerformancePanvk(id) || !maliCandidate()) return false;
        try (InputStream in=context.getAssets().open("drivers/"+performanceZip(id))) {
            return in.read()>=0;
        } catch (IOException ignored) { return false; }
    }
    private static DriverArchive.Installed bundledPerformancePanvk(Context context,String id) throws Exception {
        if (!hasPerformancePanvk(context,id)) throw new IOException("Experimental PanVK unavailable");
        final String sha=PERF_0_ID.equals(id) ? PERF_0_SHA : PERF_1_SHA;
        try {
            DriverArchive.Installed cached=DriverArchive.read(root(context),sha,Build.VERSION.SDK_INT);
            DriverArchive.validateLibrary(cached.library);
            return cached;
        } catch (IOException missing) { DriverArchive.delete(root(context),sha); }
        try (InputStream in=context.getAssets().open("drivers/"+performanceZip(id))) {
            DriverArchive.Installed installed=DriverArchive.install(root(context),in,Build.VERSION.SDK_INT,file -> {
                JSONObject json=new JSONObject(new String(Files.readAllBytes(file.toPath()),StandardCharsets.UTF_8));
                if (json.has("schemaVersion") && json.optInt("schemaVersion")!=1)
                    throw new IOException("Unsupported PanVK schema");
                if (!"libvulkan_panfrost.so".equals(json.getString("libraryName")))
                    throw new IOException("Unexpected PanVK library name");
                return new DriverArchive.Metadata(performancePanvkLabel(id),json.getString("libraryName"),
                                                  Math.max(35,json.optInt("minApi",35)));
            });
            if (!sha.equals(installed.id)) {
                DriverArchive.delete(root(context),installed.id);
                throw new IOException("Experimental PanVK archive checksum mismatch");
            }
            return installed;
        }
    }
    private static final String PANVK_V4_ZIP="Bachata-PanVK-V4-0.2.6.zip";
    public static boolean hasPanvkV4(Context context) {
        if (!maliCandidate() || Build.VERSION.SDK_INT<35) return false;
        try (InputStream in=context.getAssets().open("drivers/"+PANVK_V4_ZIP+".sha256")) {
            return in.read()>=0;
        } catch (IOException ignored) { return false; }
    }
    private static DriverArchive.Installed bundledPanvkV4(Context context) throws Exception {
        if (!hasPanvkV4(context)) throw new IOException("PanVK V4 unavailable");
        final String sha;
        try (BufferedReader r=new BufferedReader(new InputStreamReader(
                context.getAssets().open("drivers/"+PANVK_V4_ZIP+".sha256"),StandardCharsets.US_ASCII))) {
            sha=r.readLine();
        }
        if (sha==null || !sha.matches("[0-9a-f]{64}")) throw new IOException("Invalid PanVK V4 checksum");
        try {
            DriverArchive.Installed cached=DriverArchive.read(root(context),sha,Build.VERSION.SDK_INT);
            DriverArchive.validateLibrary(cached.library);
            return cached;
        } catch (IOException missing) { DriverArchive.delete(root(context),sha); }
        try (InputStream in=context.getAssets().open("drivers/"+PANVK_V4_ZIP)) {
            DriverArchive.Installed installed=DriverArchive.install(root(context),in,Build.VERSION.SDK_INT,file -> {
                JSONObject json=new JSONObject(new String(Files.readAllBytes(file.toPath()),StandardCharsets.UTF_8));
                if (json.has("schemaVersion") && json.optInt("schemaVersion")!=1)
                    throw new IOException("Unsupported PanVK V4 driver schema");
                return new DriverArchive.Metadata("PanVK V4 (Bachata 0.2.6)",json.getString("libraryName"),
                                                  Math.max(35,json.optInt("minApi",35)));
            });
            if (!sha.equals(installed.id)) {
                DriverArchive.delete(root(context),installed.id);
                throw new IOException("PanVK V4 archive checksum mismatch");
            }
            return installed;
        }
    }

    public static boolean supported(Context context) {
        return RuntimeVariant.bionic();
    }
    private static File root(Context context) { return new File(context.getFilesDir(),"gpu-drivers"); }
    public static String selected(Context context) {
        return context.getSharedPreferences("gow3",Context.MODE_PRIVATE).getString("gpu_driver","auto");
    }
    // The hardware route is fixed for this process, independent of manual ICD selection.
    // Never route Adreno, Exynos or unsupported Mali into the R30 renderer.
    private static Boolean maliRuntime;
    public static synchronized boolean useMaliRuntime(Context context) {
        if (!RuntimeVariant.nativeAot()) return false;
        if (maliRuntime==null) maliRuntime=!adrenoCandidate() && maliCandidate();
        return maliRuntime;
    }
    public static void select(Context context,String value) throws IOException {
        if (!supported(context)) throw new IOException("Custom drivers require the Bionic runtime");
        if (value.startsWith("custom:")) DriverArchive.read(root(context),value.substring(7),Build.VERSION.SDK_INT);
        else if (isPerformancePanvk(value)) { if (!hasPerformancePanvk(context,value)) throw new IOException("Experimental PanVK unavailable"); }
        else if ("panvk-v4".equals(value)) { if (!hasPanvkV4(context)) throw new IOException("PanVK V4 unavailable"); }
        else if ("panvk".equals(value) || "panvk-next".equals(value)) { if (!maliCandidate() || Build.VERSION.SDK_INT<35) throw new IOException("PanVK requires Mali and Android 15+"); }
        else if (!Arrays.asList("auto","gen8","adreno7xx","system").contains(value)) throw new IOException("Invalid driver selection");
        if (!context.getSharedPreferences("gow3",Context.MODE_PRIVATE).edit().putString("gpu_driver",value).commit())
            throw new IOException("Cannot save driver selection");
    }
    public static List<DriverArchive.Installed> installed(Context context) {
        List<DriverArchive.Installed> result=new ArrayList<>(); File[] files=root(context).listFiles();
        if (files!=null) for (File file:files) if (file.isDirectory() && file.getName().matches("[0-9a-f]{64}")) {
            try { result.add(DriverArchive.read(root(context),file.getName(),Build.VERSION.SDK_INT)); }
            catch (IOException ignored) { /* Incomplete packages cannot be selected. */ }
        }
        result.sort(Comparator.comparing(d -> d.name,String.CASE_INSENSITIVE_ORDER)); return result;
    }
    public static DriverArchive.Installed importDriver(Context context,Uri uri) throws Exception {
        if (!supported(context)) throw new IOException("Custom drivers require the Bionic runtime");
        DriverArchive.Installed result;
        try (InputStream in=context.getContentResolver().openInputStream(uri)) {
            if (in==null) throw new IOException("Cannot open driver ZIP");
            result=DriverArchive.install(root(context),in,Build.VERSION.SDK_INT,file -> {
                JSONObject json=new JSONObject(new String(Files.readAllBytes(file.toPath()),StandardCharsets.UTF_8));
                // PanVK and most standard adrenotools ZIPs omit the fork's
                // private schemaVersion. Keep rejecting unknown explicit schemas.
                if (json.has("schemaVersion") && json.optInt("schemaVersion")!=1)
                    throw new IOException("Unsupported driver package schema");
                return new DriverArchive.Metadata(json.optString("name","Android Vulkan driver"),
                                                  json.getString("libraryName"),json.optInt("minApi",28));
            });
        }
        select(context,"custom:"+result.id); return result;
    }
    public static String error(Context context,Exception error) {
        int message=R.string.gpu_driver_invalid;
        if (error instanceof DriverArchive.Rejected) {
            DriverArchive.Reason reason=((DriverArchive.Rejected)error).reason;
            if (reason==DriverArchive.Reason.WRONG_ABI) message=R.string.gpu_driver_wrong_abi;
            if (reason==DriverArchive.Reason.NEWER_ANDROID) message=R.string.gpu_driver_newer_android;
        }
        return context.getString(message);
    }
    /** Explicit choices never fall back to a different driver after a load failure. */
    public static void configureEnvironment(Context context,Map<String,String> environment) throws IOException {
        String selection=exynosDevice() ? "system" : selected(context);
        environment.remove("GOW3_CUSTOM_VULKAN_DRIVER"); environment.remove("GOW3_VULKAN_DRIVER");
        if (isPerformancePanvk(selection)) {
            try {
                DriverArchive.Installed drv=bundledPerformancePanvk(context,selection);
                DriverArchive.validateLibrary(drv.library);
                environment.put("GOW3_BIONIC_DRIVER","custom");
                environment.put("GOW3_CUSTOM_VULKAN_DRIVER",drv.library.getAbsolutePath());
                environment.put("GOW3_GPU_AUTO_REASON",performancePanvkLabel(selection)+" (explicit)");
                environment.put("GOW3_MALI_PREPARE_CACHED_PIPELINES","1");
                if (PERF_0_ID.equals(selection)) {
                    // Keep real BC texture caching and the upstream compatible-draw batching,
                    // but do not opt into lossy modes or speculative framebuffer elision.
                    environment.put("PANVK_UPLOAD_CACHE","1");
                    environment.put("PANVK_TEXTURE_CACHE","1");
                    environment.put("PANVK_DEAD_DRAW","0");
                    environment.put("PANVK_LOAD_DONTCARE","0");
                    environment.put("PANVK_CLEAR_ELIDE","0");
                    environment.put("PANVK_CULL_EMPTY_DRAW","0");
                    environment.put("PANVK_LOW_QUALITY","0");
                }
                return;
            } catch (Exception ex) { throw new IOException("Selected performance PanVK failed",ex); }
        }
        if ("panvk-v4".equals(selection)) {
            try {
                DriverArchive.Installed drv=bundledPanvkV4(context);
                DriverArchive.validateLibrary(drv.library);
                environment.put("GOW3_BIONIC_DRIVER","custom");
                environment.put("GOW3_CUSTOM_VULKAN_DRIVER",drv.library.getAbsolutePath());
                environment.put("GOW3_GPU_AUTO_REASON","PanVK V4 (Bachata 0.2.6 explicit)");
                environment.put("GOW3_MALI_PREPARE_CACHED_PIPELINES","1");
                return;
            } catch (Exception ex) { throw new IOException("Selected PanVK V4 failed",ex); }
        }
        // Automatic Mali selects PanVK only when Android 15+ is available.
        // Manual selections never get silently replaced with a different driver.
        if ("panvk".equals(selection) || "panvk-next".equals(selection) ||
            ("auto".equals(selection) && maliCandidate())) {
            if (Build.VERSION.SDK_INT>=35) {
                try {
                    // The PanVK V3 source matches the Bachata 0.2.5 Mali
                    // patch series. Do not silently override this parity
                    // baseline with the separate 26.3.1 driver.
                    final boolean wantNext = "panvk-next".equals(selection);
                    DriverArchive.Installed drv = bundledPanvk(context, wantNext);
                    DriverArchive.validateLibrary(drv.library);
                    environment.put("GOW3_BIONIC_DRIVER","custom");
                    environment.put("GOW3_CUSTOM_VULKAN_DRIVER",drv.library.getAbsolutePath());
                    environment.put("GOW3_GPU_AUTO_REASON",
                        wantNext
                            ? "PanVK 26.3.1 (explicit alternative)"
                            : "PanVK 3.2 (Bachata V3 Mali parity)");
                    return;
                } catch (Exception ex) {
                    if ("panvk".equals(selection) || "panvk-next".equals(selection))
                        throw new IOException("Selected PanVK driver failed",ex);
                    android.util.Log.w("GoW3","Automatic PanVK unavailable; use system Vulkan",ex);
                }
            }
            if ("panvk".equals(selection) || "panvk-next".equals(selection))
                throw new IOException("PanVK needs Android 15+");
            environment.put("GOW3_BIONIC_DRIVER","system");
            environment.put("GOW3_GPU_AUTO_REASON","Mali PanVK unavailable; using system Vulkan");
            return;
        }
        if (selection.startsWith("custom:")) {
            DriverArchive.Installed driver=DriverArchive.read(root(context),selection.substring(7),Build.VERSION.SDK_INT);
            DriverArchive.validateLibrary(driver.library);
            environment.put("GOW3_BIONIC_DRIVER","custom");
            environment.put("GOW3_CUSTOM_VULKAN_DRIVER",driver.library.getAbsolutePath());
        } else {
            if (!Arrays.asList("auto","gen8","adreno7xx","system").contains(selection)) throw new IOException("Invalid driver selection");
            // Old preferences must never force an Adreno HAL onto Exynos/Mali.
            if (("auto".equals(selection) && !adrenoCandidate()) ||
                (("gen8".equals(selection) || "adreno7xx".equals(selection)) && !adrenoCandidate()))
                selection="system";
            environment.put("GOW3_BIONIC_DRIVER",selection);
        }
    }
}
