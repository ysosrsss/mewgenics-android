package ch.plum.mewgenics;

import android.content.ComponentName;
import android.content.Context;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.content.pm.ShortcutInfo;
import android.content.pm.ShortcutManager;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.ImageDecoder;
import android.graphics.Paint;
import android.graphics.Rect;
import android.graphics.drawable.Icon;
import android.util.Log;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.RandomAccessFile;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.util.Collections;

/**
 * The icon in the player's own Mewgenics.exe instead of the app's: on the home screen, in the menu and on the loading screen.
 * Android lets an app change its icon only to one it brought along, but an app can ask the home screen to add a shortcut with
 * any picture. Phones draw the app's icon small into the corner of such a shortcut, so meanwhile that one is plain black.
 */
final class GameIcon {
    private static final String ID = "own_icon";
    private static final int RT_ICON = 3, RT_GROUP_ICON = 14, MAX = 4 << 20;

    private GameIcon() { }

    private static Bitmap decode(ImageDecoder.Source src) throws IOException {
        return ImageDecoder.decodeBitmap(src, (d, info, s) -> {
            d.setAllocator(ImageDecoder.ALLOCATOR_SOFTWARE);     // drawn into another bitmap, and its pixels are read
        });
    }

    /** The largest icon of a Windows executable: resources / group icon / first group, then the icon it names. */
    static Bitmap fromExe(File exe) throws IOException {
        try (RandomAccessFile f = new RandomAccessFile(exe, "r")) {
            Exe x = new Exe(f);
            ByteBuffer group = x.leaf(x.entry(0, RT_GROUP_ICON));
            int n = group.getShort(4) & 0xffff, best = -1, bestSize = 0;
            for (int i = 0; i < n; i++) {
                int o = 6 + 14 * i, w = group.get(o) & 0xff, size = (w == 0 ? 256 : w) * 64 + (group.getShort(o + 6) & 0xff);
                if (size > bestSize) { bestSize = size; best = o; }
            }
            if (best < 0) throw new IOException("empty icon group");
            ByteBuffer icon = x.leaf(x.entry(x.entry(0, RT_ICON) & 0x7fffffff, group.getShort(best + 12) & 0xffff));
            // as an .ico file with this one picture
            ByteBuffer ico = ByteBuffer.allocate(22 + icon.capacity()).order(ByteOrder.LITTLE_ENDIAN);
            ico.putShort((short) 0).putShort((short) 1).putShort((short) 1);
            for (int i = 0; i < 8; i++) ico.put(group.get(best + i));
            ico.putInt(icon.capacity()).putInt(22).put(icon);
            ico.rewind();
            return decode(ImageDecoder.createSource(ico));
        } catch (RuntimeException e) { throw new IOException(e); }
    }

    /** Just enough of the PE format to walk its resource tree. */
    private static final class Exe {
        final RandomAccessFile f;
        final long root;
        final ByteBuffer sections;

        Exe(RandomAccessFile f) throws IOException {
            this.f = f;
            long pe = read(0x3c, 4).getInt(0) & 0xffffffffL;
            ByteBuffer h = read(pe, 24);
            sections = read(pe + 24 + (h.getShort(20) & 0xffff), 40 * (h.getShort(6) & 0xffff));
            root = offset(read(pe + 24 + 112 + 16, 4).getInt(0));      // data directory 2: resources (PE32+)
        }

        ByteBuffer read(long at, int n) throws IOException {
            if (n < 0 || n > MAX) throw new IOException("bad size " + n);
            byte[] b = new byte[n];
            f.seek(at);
            f.readFully(b);
            return ByteBuffer.wrap(b).order(ByteOrder.LITTLE_ENDIAN);
        }

        long offset(int rva) throws IOException {
            for (int o = 0; o + 40 <= sections.capacity(); o += 40) {
                int va = sections.getInt(o + 12), len = Math.max(sections.getInt(o + 8), sections.getInt(o + 16));
                if (rva >= va && rva < va + len) return (sections.getInt(o + 20) & 0xffffffffL) + (rva - va);
            }
            throw new IOException("no section for " + Integer.toHexString(rva));
        }

        /** Entry of a directory: the one with this id, or the first one for id -1. */
        int entry(int dir, int id) throws IOException {
            ByteBuffer h = read(root + dir, 16);
            int n = (h.getShort(12) & 0xffff) + (h.getShort(14) & 0xffff);
            ByteBuffer e = read(root + dir + 16, 8 * n);
            for (int i = 0; i < n; i++) if (id == -1 || e.getInt(8 * i) == id) return e.getInt(8 * i + 4);
            throw new IOException("no resource " + id);
        }

        ByteBuffer leaf(int at) throws IOException {
            for (int depth = 0; at < 0; depth++) {       // the top bit marks a directory
                if (depth > 3) throw new IOException("resource tree too deep");
                at = entry(at & 0x7fffffff, -1);
            }
            ByteBuffer d = read(root + at, 8);
            return read(offset(d.getInt(0)), d.getInt(4));
        }
    }

    /** The icon without its frame. It has rounded corners with a thin light rim, which would show as a line inside the
     *  home screen's own shape: everything within 4 pixels of a see-through one becomes black like the rest of it. */
    private static Bitmap withoutRim(Bitmap b) {
        final int w = b.getWidth(), h = b.getHeight(), r = 4;
        int[] in = new int[w * h];
        b.getPixels(in, 0, w, 0, 0, w, h);
        int[] out = in.clone();
        for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
            boolean rim = x < r || y < r || x >= w - r || y >= h - r;
            for (int v = y - r; v <= y + r && !rim; v++) for (int u = x - r; u <= x + r && !rim; u++) rim = Color.alpha(in[v * w + u]) < 250;
            if (rim) out[y * w + x] = Color.BLACK;
        }
        return Bitmap.createBitmap(out, w, h, Bitmap.Config.ARGB_8888);
    }

    /** What the home screen cuts its shape from: 108 units, of which it shows the middle 72. The paw reaches the edges of its
     *  picture, so it gets 63 of them: round shapes need the room. */
    private static Bitmap adaptive(Bitmap b) {
        final int full = 432, shown = 252, m = (full - shown) / 2;
        Bitmap out = Bitmap.createBitmap(full, full, Bitmap.Config.ARGB_8888);
        Canvas c = new Canvas(out);
        c.drawColor(Color.BLACK);
        c.drawBitmap(b, null, new Rect(m, m, m + shown, m + shown), new Paint(Paint.FILTER_BITMAP_FLAG | Paint.ANTI_ALIAS_FLAG));
        return out;
    }

    /** The paw alone, for the menu and the loading screen: the darker a pixel, the more see-through. */
    private static Bitmap paw(Bitmap b) {
        final int w = b.getWidth(), h = b.getHeight();
        int[] p = new int[w * h];
        b.getPixels(p, 0, w, 0, 0, w, h);
        final int NIGHT = 6;            // the background is not quite black
        int light = 0, color = 0;
        for (int c : p) { int g = Color.green(c); if (g > light) { light = g; color = c; } }
        int x0 = w, y0 = h, x1 = -1, y1 = -1;
        for (int i = 0; i < p.length; i++) {
            int a = light <= NIGHT ? 0 : Math.max(0, Color.green(p[i]) - NIGHT) * 255 / (light - NIGHT);
            p[i] = (color & 0xffffff) | a << 24;
            if (a > 40) { x0 = Math.min(x0, i % w); x1 = Math.max(x1, i % w); y0 = Math.min(y0, i / w); y1 = Math.max(y1, i / w); }
        }
        Bitmap all = Bitmap.createBitmap(p, w, h, Bitmap.Config.ARGB_8888);
        return x1 < 0 ? all : Bitmap.createBitmap(all, x0, y0, x1 - x0 + 1, y1 - y0 + 1);
    }

    // ---- on the phone

    /** Names of the two aliases in the manifest: the app's own icon and the black one. One of them is on at a time. */
    private static ComponentName alias(Context c, boolean black) {
        return new ComponentName(c, black ? "ch.plum.mewgenics.LauncherBlack" : "ch.plum.mewgenics.Launcher");
    }

    private static void enable(Context c, boolean black, boolean on) {
        c.getPackageManager().setComponentEnabledSetting(alias(c, black), on ? PackageManager.COMPONENT_ENABLED_STATE_ENABLED
                : PackageManager.COMPONENT_ENABLED_STATE_DISABLED, PackageManager.DONT_KILL_APP);
    }

    private static boolean enabled(Context c, boolean black) {
        int s = c.getPackageManager().getComponentEnabledSetting(alias(c, black));
        return s == PackageManager.COMPONENT_ENABLED_STATE_DEFAULT ? !black : s == PackageManager.COMPONENT_ENABLED_STATE_ENABLED;
    }

    /** The game's icon is in use. While both are on, the home screen is still asking the player. */
    static boolean on(Context c) { return enabled(c, true) && !enabled(c, false); }
    static boolean asking(Context c) { return enabled(c, true) && enabled(c, false); }

    private static File file(Context c) { return new File(c.getFilesDir(), "game_paw.png"); }

    /** The game's paw, or null while the app's own is in use. */
    static Bitmap paw(Context c) { return on(c) ? BitmapFactory.decodeFile(file(c).getPath()) : null; }

    private static ShortcutInfo pinned(ShortcutManager sm) {
        for (ShortcutInfo p : sm.getPinnedShortcuts()) if (ID.equals(p.getId())) return p;
        return null;
    }

    static boolean isPinned(Context c) {
        ShortcutManager sm = c.getSystemService(ShortcutManager.class);
        return sm != null && pinned(sm) != null;
    }

    private static ShortcutInfo shortcut(Context c, boolean black, Icon icon) {
        // the same intent as the icon in the list of apps: a running game comes to the front instead of being started again
        Intent i = new Intent(Intent.ACTION_MAIN).addCategory(Intent.CATEGORY_LAUNCHER).setComponent(alias(c, black))
                .setFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_RESET_TASK_IF_NEEDED);
        return new ShortcutInfo.Builder(c, ID).setShortLabel(c.getString(R.string.app_name)).setActivity(alias(c, black))
                .setIcon(icon).setIntent(i).build();
    }

    private static boolean update(ShortcutManager sm, ShortcutInfo s) {
        sm.enableShortcuts(Collections.singletonList(ID));
        return sm.updateShortcuts(Collections.singletonList(s));
    }

    /** Reads the icon and asks the home screen to add it; finish() or cancel() follows. Returns 0 or what went wrong. */
    static int ask(Context c, File exe) {
        ShortcutManager sm = c.getSystemService(ShortcutManager.class);
        if (sm == null || !sm.isRequestPinShortcutSupported()) return R.string.icon_unsupported;
        try {
            Bitmap b = withoutRim(fromExe(exe));
            try (FileOutputStream o = new FileOutputStream(file(c))) { paw(b).compress(Bitmap.CompressFormat.PNG, 100, o); }
            // The small icon in the corner is that of the activity the shortcut belongs to. It has to be on before that.
            enable(c, true, true);
            ShortcutInfo s = shortcut(c, true, Icon.createWithAdaptiveBitmap(adaptive(b)));
            if (pinned(sm) != null ? update(sm, s) : sm.requestPinShortcut(s, null)) return 0;      // pinned: from the last time
        } catch (IOException | RuntimeException e) { Log.w("Mewgenics", "game icon", e); }
        if (!on(c)) cancel(c);          // on: only the shortcut was missing
        return R.string.icon_failed;
    }

    /** The icon is on the home screen: the app's own one goes. */
    static void finish(Context c) { enable(c, false, false); }

    static void cancel(Context c) {
        enable(c, false, true);
        enable(c, true, false);
    }

    /** Back to the app's own icon. Only the player can take the shortcut off the home screen, so it gets that icon too. */
    static void off(Context c) {
        enable(c, false, true);         // a shortcut can only belong to an activity that is on
        plain(c);
        enable(c, true, false);
    }

    private static void plain(Context c) {
        ShortcutManager sm = c.getSystemService(ShortcutManager.class);
        try {
            if (sm != null && pinned(sm) != null) update(sm, shortcut(c, false, Icon.createWithResource(c, R.mipmap.ic_launcher)));
        } catch (RuntimeException e) { Log.w("Mewgenics", "game icon", e); }
    }

    /** A shortcut that is grey and dead although the app's own icon is in use, as the first trial versions left it. */
    static void revive(Context c) {
        ShortcutManager sm = c.getSystemService(ShortcutManager.class);
        if (sm == null || enabled(c, true)) return;
        ShortcutInfo p = pinned(sm);
        if (p != null && !p.isEnabled()) plain(c);
    }
}
