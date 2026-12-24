package ch.plum.mewgenics;

import android.content.ComponentName;
import android.content.Context;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.content.pm.ShortcutInfo;
import android.content.pm.ShortcutManager;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Color;
import android.graphics.ImageDecoder;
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
 * The paw of the game's icon, for the menu and the loading screen, from the player's own Mewgenics.exe: the picture belongs to the
 * makers of the game, so it is neither in this app nor in its icon. Until the game is imported there is the app's own paw.
 */
final class GameIcon {
    private static final int RT_ICON = 3, RT_GROUP_ICON = 14, MAX = 4 << 20;
    private static final String PAW = "game_paw1-";       // the number: how paw() draws it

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

    /** The paw made from this Mewgenics.exe, or null without one. A new version of the game may bring another picture. */
    static File file(Context c) {
        File exe = new File(Launcher.gameDir(c), "Mewgenics.exe");
        return exe.isFile() ? new File(c.getFilesDir(), PAW + exe.length() + "-" + exe.lastModified() + ".png") : null;
    }

    /** The game's paw, or null: not imported yet, or an icon that cannot be read. Slow (some 0.1 s) only the first time. */
    static Bitmap paw(Context c) {
        File f = file(c);
        if (f == null) return null;
        Bitmap b = f.isFile() ? BitmapFactory.decodeFile(f.getPath()) : null;
        if (b != null) return b;
        try {
            b = paw(withoutRim(fromExe(new File(Launcher.gameDir(c), "Mewgenics.exe"))));
            File[] old = c.getFilesDir().listFiles((d, n) -> n.startsWith("game_paw"));
            if (old != null) for (File o : old) o.delete();
            File part = File.createTempFile("paw", null, c.getCacheDir());      // the game runs in a process of its own and may do the same
            try (FileOutputStream o = new FileOutputStream(part)) { b.compress(Bitmap.CompressFormat.PNG, 100, o); }
            if (!part.renameTo(f)) part.delete();
        } catch (IOException | RuntimeException e) { Log.w("Mewgenics", "game icon", e); }
        return b;
    }

    /** Test builds of 0.4.2 could put the game's icon on the home screen as a shortcut and made the app's own one black. Undone
     *  here: the app's icon comes back, and the shortcut, which only the player can remove, gets it too and still starts the
     *  game. True if there was something to undo: the menu then has to go on in a new task. */
    static boolean undoShortcut(Context c) {
        ComponentName own = new ComponentName(c, "ch.plum.mewgenics.Launcher"), black = new ComponentName(c, "ch.plum.mewgenics.LauncherBlack");
        PackageManager pm = c.getPackageManager();
        if (pm.getComponentEnabledSetting(black) != PackageManager.COMPONENT_ENABLED_STATE_ENABLED) return false;
        pm.setComponentEnabledSetting(own, PackageManager.COMPONENT_ENABLED_STATE_ENABLED, PackageManager.DONT_KILL_APP);
        ShortcutManager sm = c.getSystemService(ShortcutManager.class);
        try {
            // not disableShortcuts: the home screen of Android 11 loses its icons at the next start if one of them is grey
            if (sm != null) for (ShortcutInfo p : sm.getPinnedShortcuts()) if (p.getId().equals("own_icon"))
                sm.updateShortcuts(Collections.singletonList(new ShortcutInfo.Builder(c, p.getId()).setShortLabel(c.getString(R.string.app_name)).setActivity(own)
                        .setIcon(Icon.createWithResource(c, R.mipmap.ic_launcher))
                        .setIntent(new Intent(Intent.ACTION_MAIN).addCategory(Intent.CATEGORY_LAUNCHER).setComponent(own)
                                .setFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_RESET_TASK_IF_NEEDED)).build()));
        } catch (RuntimeException e) { Log.w("Mewgenics", "shortcut", e); }
        pm.setComponentEnabledSetting(black, PackageManager.COMPONENT_ENABLED_STATE_DISABLED, PackageManager.DONT_KILL_APP);
        return true;
    }
}
