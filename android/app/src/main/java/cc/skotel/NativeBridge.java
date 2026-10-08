package cc.skotel;
import android.content.res.AssetManager;

public final class NativeBridge {
    static {
        System.loadLibrary("skotel");
    }

    private NativeBridge() {
    }

    public static native long create(String bundle, AssetManager assets);

    public static native String update(long handle, String source);

    public static native String installSampleCatalog(long handle, String root, String manifestPath);

    public static native String validateSampleCatalog(String root, String manifestPath);

    public static native String play(long handle);

    public static native void signalPause(long handle);

    public static native void pause(long handle);

    public static native String status(long handle);

    public static native void destroy(long handle);
}
