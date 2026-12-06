package ro.cobrabm.fexdroid;

import com.gow3.android.BuildConfig;

/** Capabilities are build properties, never inferred from the Android sandbox name.
 * The Java/JNI namespace stays compatible with the hash-pinned upstream runtime. */
public final class RuntimeVariant {
    public static boolean bionic() { return BuildConfig.BIONIC_RUNTIME; }
    public static boolean nativeAot() { return BuildConfig.NATIVE_AOT; }
    private RuntimeVariant() {}
}
