package ch.plum.mewgenics;

import android.content.ContentResolver;
import android.content.Context;
import android.database.Cursor;
import android.database.sqlite.SQLiteDatabase;
import android.net.Uri;
import android.provider.OpenableColumns;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.text.SimpleDateFormat;
import java.util.Date;
import java.util.Locale;

/**
 * Import and export Mewgenics PC save files (steamcampaign01.sav .. steamcampaign03.sav).
 *
 * On Windows Steam, saves live in %APPDATA%\Glaiel Games\Mewgenics\<SteamID64>\saves\.
 * This port uses fake SteamID 76561197960265729 (0x0110000100000001); the game loads the saves of
 * any Steam account. On import, we validate the SQLite3 database on a copy, back up any existing
 * save in the target slot, remove stale WAL/SHM sidecars, and store the file byte for byte.
 */
final class SaveManager {
    static final String STEAM_ID = "76561197960265729";
    static final String[] SLOT_FILES = {
        "steamcampaign01.sav",
        "steamcampaign02.sav",
        "steamcampaign03.sav"
    };

    static final class Result {
        final boolean ok;
        final String message;
        Result(boolean ok, String message) { this.ok = ok; this.message = message; }
    }

    static File savesDir(File userDir) {
        return new File(userDir, "pref/Glaiel Games/Mewgenics/" + STEAM_ID + "/saves");
    }

    static File slotFile(File userDir, int slotIndex) {
        return new File(savesDir(userDir), SLOT_FILES[slotIndex]);
    }

    static String displayName(ContentResolver cr, Uri uri) {
        try (Cursor c = cr.query(uri, new String[] { OpenableColumns.DISPLAY_NAME }, null, null, null)) {
            if (c != null && c.moveToFirst()) {
                String s = c.getString(0);
                if (s != null && !s.isEmpty()) return s;
            }
        } catch (Exception ignored) {}
        String p = uri.getLastPathSegment();
        return p != null ? p : "save.sav";
    }

    /** Guess target slot (0..2) from filename like steamcampaign02.sav, defaulting to 0. */
    static int guessSlot(String filename) {
        if (filename == null) return 0;
        String l = filename.toLowerCase(Locale.ROOT);
        if (l.contains("03") || l.contains("slot3") || l.endsWith("3.sav")) return 2;
        if (l.contains("02") || l.contains("slot2") || l.endsWith("2.sav")) return 1;
        return 0;
    }

    static String slotSummary(Context ctx, File userDir, int slotIndex) {
        File f = slotFile(userDir, slotIndex);
        if (!f.isFile() || f.length() == 0) return ctx.getString(R.string.save_slot_empty, slotIndex + 1);
        SimpleDateFormat fmt = new SimpleDateFormat("dd.MM. HH:mm", Locale.getDefault());
        return ctx.getString(R.string.save_slot_info, slotIndex + 1,
                Math.max(1.0, f.length() / 1024.0), fmt.format(new Date(f.lastModified())));
    }

    static String allSlotsSummary(Context ctx, File userDir) {
        StringBuilder sb = new StringBuilder();
        for (int i = 0; i < SLOT_FILES.length; i++) {
            if (i > 0) sb.append("  ·  ");
            sb.append(slotSummary(ctx, userDir, i));
        }
        return sb.toString();
    }

    static Result importSave(Context ctx, ContentResolver cr, Uri srcUri, File userDir, int slotIndex) {
        File dir = savesDir(userDir);
        dir.mkdirs();
        File target = slotFile(userDir, slotIndex);
        File tmp = new File(dir, target.getName() + ".import_tmp");
        File work = new File(ctx.getCacheDir(), target.getName() + ".import");
        try {
            try (InputStream in = cr.openInputStream(srcUri)) {
                if (in == null) return new Result(false, ctx.getString(R.string.save_err_open));
                byte[] hdr = new byte[16];
                int hread = readFully(in, hdr);
                byte[] magic = "SQLite format 3\0".getBytes(StandardCharsets.US_ASCII);
                if (hread < 16 || !bytesEqual(hdr, magic)) {
                    return new Result(false, ctx.getString(R.string.save_err_not_sqlite));
                }
                try (OutputStream out = new FileOutputStream(tmp)) {
                    out.write(hdr, 0, hread);
                    byte[] buf = new byte[65536];
                    int n;
                    while ((n = in.read(buf)) > 0) out.write(buf, 0, n);
                }
            }

            // Validate it on a copy: Android deletes a database that it takes for corrupt
            readableCopy(tmp, work);
            try (SQLiteDatabase db = SQLiteDatabase.openDatabase(work.getPath(), null,
                    SQLiteDatabase.OPEN_READONLY | SQLiteDatabase.NO_LOCALIZED_COLLATORS)) {
                if (!tableExists(db, "properties") && !tableExists(db, "cats")) {
                    tmp.delete();
                    return new Result(false, ctx.getString(R.string.save_err_no_tables));
                }
                try (Cursor c = db.rawQuery("PRAGMA quick_check(1)", null)) {
                    if (!c.moveToFirst() || !"ok".equals(c.getString(0))) throw new IOException(c.getCount() > 0 ? c.getString(0) : "quick_check");
                }
            } catch (Exception e) {
                tmp.delete();
                return new Result(false, ctx.getString(R.string.save_err_db, e.getMessage()));
            }

            // Back up any existing save in this slot before replacing
            if (target.isFile() && target.length() > 0) {
                File bakDir = new File(dir, "backups");
                bakDir.mkdirs();
                String ts = new SimpleDateFormat("yyyyMMdd_HHmmss", Locale.ROOT).format(new Date());
                File bak = new File(bakDir, target.getName() + ".pre_import_" + ts + ".sav");
                copyFile(target, bak);
            }

            // Remove stale WAL/SHM/journal sidecars
            new File(target.getPath() + "-wal").delete();
            new File(target.getPath() + "-shm").delete();
            new File(target.getPath() + "-journal").delete();

            if (!tmp.renameTo(target)) {
                target.delete();
                if (!tmp.renameTo(target)) {
                    tmp.delete();
                    return new Result(false, ctx.getString(R.string.save_err_overwrite));
                }
            }
            return new Result(true, ctx.getString(R.string.save_import_ok,
                    slotIndex + 1, target.getName()));
        } catch (Exception e) {
            tmp.delete();
            return new Result(false, ctx.getString(R.string.save_import_failed, e.getMessage()));
        } finally {
            SQLiteDatabase.deleteDatabase(work);
        }
    }

    /**
     * A copy for the check. The game's tables are STRICT, which SQLite knows from 3.37 on (Android 14): for an older one that word
     * is blanked out. Not for a newer one: without it the check calls a number kept as text damage ("TEXT value in properties.data").
     */
    private static void readableCopy(File sav, File copy) throws IOException {
        byte[] raw = java.nio.file.Files.readAllBytes(sav.toPath());
        byte[] pat = ") STRICT".getBytes(StandardCharsets.US_ASCII);
        int lim = knowsStrict() ? -1 : Math.min(raw.length - pat.length, 65536);
        for (int i = 0; i <= lim; i++) {
            int j = 0;
            while (j < pat.length && raw[i + j] == pat[j]) j++;
            if (j == pat.length) for (int k = 1; k < pat.length; k++) raw[i + k] = ' ';
        }
        java.nio.file.Files.write(copy.toPath(), raw);
    }

    private static boolean knowsStrict() {
        try (SQLiteDatabase db = SQLiteDatabase.create(null); Cursor c = db.rawQuery("SELECT sqlite_version()", null)) {
            c.moveToFirst();
            String[] v = c.getString(0).split("\\.");
            return Integer.parseInt(v[0]) > 3 || Integer.parseInt(v[0]) == 3 && Integer.parseInt(v[1]) >= 37;
        } catch (RuntimeException e) {
            return false;
        }
    }

    static Result exportSave(Context ctx, ContentResolver cr, File userDir, int slotIndex, Uri dstUri) {
        File src = slotFile(userDir, slotIndex);
        if (!src.isFile() || src.length() == 0) {
            return new Result(false, ctx.getString(R.string.status_slot_empty, slotIndex + 1));
        }
        try (InputStream in = new FileInputStream(src); OutputStream out = cr.openOutputStream(dstUri)) {
            if (out == null) return new Result(false, ctx.getString(R.string.save_err_write));
            byte[] buf = new byte[65536];
            int n;
            while ((n = in.read(buf)) > 0) out.write(buf, 0, n);
            return new Result(true, ctx.getString(R.string.save_export_ok, slotIndex + 1, src.getName()));
        } catch (Exception e) {
            return new Result(false, ctx.getString(R.string.save_export_failed, e.getMessage()));
        }
    }

    private static boolean tableExists(SQLiteDatabase db, String name) {
        try (Cursor c = db.rawQuery("SELECT 1 FROM sqlite_master WHERE type='table' AND name=?", new String[] { name })) {
            return c.moveToFirst();
        }
    }

    private static int readFully(InputStream in, byte[] dst) throws IOException {
        int off = 0;
        while (off < dst.length) {
            int n = in.read(dst, off, dst.length - off);
            if (n <= 0) break;
            off += n;
        }
        return off;
    }

    private static boolean bytesEqual(byte[] a, byte[] b) {
        if (a.length != b.length) return false;
        for (int i = 0; i < a.length; i++) if (a[i] != b[i]) return false;
        return true;
    }

    private static void copyFile(File src, File dst) throws IOException {
        try (InputStream in = new FileInputStream(src); OutputStream out = new FileOutputStream(dst)) {
            byte[] buf = new byte[65536];
            int n;
            while ((n = in.read(buf)) > 0) out.write(buf, 0, n);
        }
    }
}
