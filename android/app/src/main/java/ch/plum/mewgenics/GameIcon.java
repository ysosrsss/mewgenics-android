package ch.plum.mewgenics;

import android.app.Activity;
import android.content.ContentResolver;
import android.content.Intent;
import android.content.pm.ShortcutInfo;
import android.content.pm.ShortcutManager;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.ImageDecoder;
import android.graphics.Paint;
import android.graphics.Rect;
import android.graphics.drawable.Icon;
import android.net.Uri;

import java.io.File;
import java.io.IOException;
import java.io.RandomAccessFile;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.util.Collections;

/** An icon of the player's choice on the home screen: the one in their own Mewgenics.exe, or any picture. Android does not
 *  let an app change its icon in the app list to a picture it did not bring, but it can pin a shortcut with one. */
final class GameIcon {
    private static final String ID = "own_icon";
    private static final int RT_ICON = 3, RT_GROUP_ICON = 14, MAX = 4 << 20;

    private GameIcon() { }

    static Bitmap fromPicture(ContentResolver cr, Uri uri) throws IOException {
        return decode(ImageDecoder.createSource(cr, uri));
    }

    private static Bitmap decode(ImageDecoder.Source src) throws IOException {
        return ImageDecoder.decodeBitmap(src, (d, info, s) -> {
            d.setAllocator(ImageDecoder.ALLOCATOR_SOFTWARE);     // drawn into another bitmap, and its pixels are read
            int w = info.getSize().getWidth(), h = info.getSize().getHeight(), big = Math.max(w, h);
            if (big > 1024) d.setTargetSize(Math.max(1, (int) (w * 1024L / big)), Math.max(1, (int) (h * 1024L / big)));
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

    /** What the launcher cuts its shape from: 108 units, of which it shows the middle 72. The picture fills those, and the
     *  colour of its upper edge the rest, also behind transparent corners. */
    private static Bitmap adaptive(Bitmap b, boolean fromExe) {
        final int full = 432, shown = fromExe ? 252 : 288;      // the game's paw reaches the edges: room for round shapes
        int side = Math.min(b.getWidth(), b.getHeight()), x = (b.getWidth() - side) / 2, y = (b.getHeight() - side) / 2;
        int edge = b.getPixel(x + side / 2, y + side / 50);
        Bitmap out = Bitmap.createBitmap(full, full, Bitmap.Config.ARGB_8888);
        Canvas c = new Canvas(out);
        c.drawColor(Color.alpha(edge) > 200 ? edge | 0xff000000 : Color.rgb(13, 10, 15));
        int m = (full - shown) / 2;
        if (fromExe) b = withoutRim(b, Color.alpha(edge) > 200 ? edge | 0xff000000 : Color.rgb(13, 10, 15));
        c.drawBitmap(b, new Rect(x, y, x + side, y + side), new Rect(m, m, m + shown, m + shown),
                new Paint(Paint.FILTER_BITMAP_FLAG | Paint.ANTI_ALIAS_FLAG));
        return out;
    }

    /** The game's icon has its own rounded corners with a thin light rim, which would show as a line inside the launcher's
     *  shape: everything within 4 pixels of a see-through one takes the background colour. */
    private static Bitmap withoutRim(Bitmap b, int color) {
        final int w = b.getWidth(), h = b.getHeight(), r = 4;
        int[] in = new int[w * h];
        b.getPixels(in, 0, w, 0, 0, w, h);
        int[] out = in.clone();
        for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
            boolean rim = x < r || y < r || x >= w - r || y >= h - r;
            for (int v = y - r; v <= y + r && !rim; v++) for (int u = x - r; u <= x + r && !rim; u++) rim = Color.alpha(in[v * w + u]) < 250;
            if (rim) out[y * w + x] = color;
        }
        return Bitmap.createBitmap(out, w, h, Bitmap.Config.ARGB_8888);
    }

    /** Asks the home screen to add the icon, or gives the one already there the new picture. Returns what to tell the player. */
    static int pin(Activity a, Bitmap picture, boolean fromExe) {
        ShortcutManager sm = a.getSystemService(ShortcutManager.class);
        if (sm == null || !sm.isRequestPinShortcutSupported()) return R.string.icon_unsupported;
        // the same intent as the app's own icon: a running game comes to the front instead of being started again
        Intent i = new Intent(Intent.ACTION_MAIN).addCategory(Intent.CATEGORY_LAUNCHER).setClass(a, Launcher.class)
                .setFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_RESET_TASK_IF_NEEDED);
        ShortcutInfo s = new ShortcutInfo.Builder(a, ID).setShortLabel(a.getString(R.string.app_name))
                .setIcon(Icon.createWithAdaptiveBitmap(adaptive(picture, fromExe))).setIntent(i).build();
        for (ShortcutInfo p : sm.getPinnedShortcuts())
            if (ID.equals(p.getId()) && p.isEnabled())
                return sm.updateShortcuts(Collections.singletonList(s)) ? R.string.icon_changed : R.string.icon_failed;
        return sm.requestPinShortcut(s, null) ? 0 : R.string.icon_failed;
    }
}
