package ch.plum.mewgenics;

import android.app.Activity;
import android.util.Log;

import java.io.File;
import java.io.IOException;
import java.io.RandomAccessFile;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;

/**
 * Translates the whole game for this processor before the first start (jit/src/pretranslate.rs, from MewDroid Duo). Direct
 * calls between functions are linked only when that file is loaded, so without it the game runs, but slower. The work has
 * its own thread and outlives the menu's activity, which only looks at it.
 */
final class Prepare {
    private static volatile Thread thread;

    private Prepare() { }

    private static File cacheDir(Activity a) { return new File(Launcher.userDir(a), "jit_cache"); }

    /** Names what the translated code goes with: its format and the game file. */
    private static String stamp(File exe) { return BuildConfig.JIT_CACHE + " " + exe.length() + " " + exe.lastModified(); }

    static boolean needed(Activity a) {
        if (!BuildConfig.LAZY_JIT) return false;
        File dir = cacheDir(a);
        try {
            byte[] s = Files.readAllBytes(new File(dir, "stamp").toPath());
            if (!new String(s, StandardCharsets.UTF_8).equals(stamp(new File(Launcher.gameDir(a), "Mewgenics.exe")))) return true;
        } catch (IOException e) { return true; }
        File[] f = dir.listFiles((d, n) -> n.startsWith("mewjit-v" + BuildConfig.JIT_CACHE + "-") && n.endsWith(".bin"));
        return f == null || f.length == 0 || !complete(f[0]);
    }

    /** Header of jit/src/cache.rs: flag 1 at byte 24. */
    private static boolean complete(File f) {
        try (RandomAccessFile r = new RandomAccessFile(f, "r")) {
            r.seek(24);
            return (r.read() & 1) == 1;
        } catch (IOException e) { return false; }
    }

    static boolean running() { return thread != null; }

    /** 0..1000 */
    static int progress() {
        if (thread == null) return 0;
        long p = nativeProgress(), total = p & 0xffffffffL;
        return total == 0 ? 0 : (int) ((p >>> 32) * 1000 / total);
    }

    static void start(Activity a) {
        if (thread != null) return;
        System.loadLibrary("SDL3");
        System.loadLibrary("main");
        File exe = new File(Launcher.gameDir(a), "Mewgenics.exe"), dir = cacheDir(a);
        Thread t = new Thread(() -> {
            try {
                long t0 = System.nanoTime();
                dir.mkdirs();
                String stamp = stamp(exe);
                int n = nativeTranslate(exe.getPath(), dir.getPath(), Runtime.getRuntime().availableProcessors());
                Log.i("Mewgenics", "translated " + n + " functions in " + (System.nanoTime() - t0) / 1_000_000 + " ms");
                if (n > 0) Files.write(new File(dir, "stamp").toPath(), stamp.getBytes(StandardCharsets.UTF_8));
            } catch (IOException e) {
                Log.w("Mewgenics", "prepare: " + e);
            } finally {
                thread = null;
            }
        }, "prepare");
        thread = t;
        t.start();
    }

    private static native int nativeTranslate(String exe, String dir, int threads);
    private static native long nativeProgress();
}
