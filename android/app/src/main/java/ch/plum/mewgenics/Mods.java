package ch.plum.mewgenics;

import android.content.ContentResolver;
import android.content.Context;
import android.database.Cursor;
import android.net.Uri;
import android.provider.DocumentsContract;

import org.json.JSONObject;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.Charset;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Enumeration;
import java.util.List;
import java.util.Locale;
import java.util.zip.ZipEntry;
import java.util.zip.ZipException;
import java.util.zip.ZipFile;

/**
 * Mods in <game>/mods, one folder each. mods_args in android_main.c gives them to the game with -modpaths, in the order of
 * their names, and leaves out names that start with "_" (switched off) or "." (an import that is not finished) and names
 * with a space.
 */
final class Mods {
    /** The folders of resources.gpak: a mod puts its files over these. */
    private static final List<String> GAME_FOLDERS = Arrays.asList("audio", "data", "levels", "shaders", "swfs", "textures");
    private static final int MAX_FILES = 50_000;

    static final class Mod {
        File dir; String title; boolean on, dll;
    }

    static final class Result {
        final boolean ok; final String message;
        Result(boolean ok, String message) { this.ok = ok; this.message = message; }
    }

    private final Context ctx;
    private final File mods;

    Mods(Context ctx, File gameDir) { this.ctx = ctx; mods = new File(gameDir, "mods"); }

    // ---- the list ----

    List<Mod> list() {
        List<Mod> out = new ArrayList<>();
        File[] fs = mods.listFiles();
        if (fs == null) return out;
        Arrays.sort(fs, (a, b) -> bare(a.getName()).compareToIgnoreCase(bare(b.getName())));
        for (File f : fs) {
            if (!f.isDirectory() || f.getName().startsWith(".")) continue;
            Mod m = new Mod();
            m.dir = f;
            m.on = !f.getName().startsWith("_") && f.getName().indexOf(' ') < 0;
            m.title = title(f);
            m.dll = hasDll(f);
            out.add(m);
        }
        return out;
    }

    private static String bare(String name) { return name.startsWith("_") ? name.substring(1) : name; }

    private static String title(File dir) {
        String name = bare(dir.getName());
        File f = child(dir, "description.json");
        if (f == null || f.length() > 1 << 20) return name;
        try (InputStream in = new FileInputStream(f)) {
            byte[] b = new byte[(int) f.length()];
            int n = 0, k;
            while (n < b.length && (k = in.read(b, n, b.length - n)) > 0) n += k;
            String s = new String(b, 0, n, StandardCharsets.UTF_8);
            JSONObject o = new JSONObject(s.startsWith("\ufeff") ? s.substring(1) : s);
            String t = o.optString("title", o.optString("name", "")).trim(), v = o.optString("version", "").trim();
            if (t.isEmpty()) return name;
            if (t.length() > 80) t = t.substring(0, 80) + "…";
            return v.isEmpty() || v.length() > 20 ? t : t + " (" + v + ")";
        } catch (Exception e) { return name; }
    }

    boolean setOn(Mod m, boolean on) {
        String to = (on ? "" : "_") + clean(bare(m.dir.getName()));
        if (to.equals(m.dir.getName())) return true;
        File f = new File(mods, to);
        return !f.exists() && m.dir.renameTo(f);
    }

    static boolean delete(File f) {
        File[] fs = f.listFiles();
        if (fs != null) for (File c : fs) delete(c);
        return f.delete();
    }

    // ---- adding ----

    Result addZip(Uri uri) {
        ContentResolver cr = ctx.getContentResolver();
        File zip = new File(ctx.getCacheDir(), "mod.zip"), tmp = tmp();
        try {
            try (InputStream in = cr.openInputStream(uri); OutputStream out = new FileOutputStream(zip)) {
                if (in == null) throw new IOException(ctx.getString(R.string.save_err_open));
                copy(in, out, ctx.getCacheDir());
            }
            try { unzip(zip, tmp, StandardCharsets.UTF_8); }
            catch (IllegalArgumentException e) { delete(tmp); unzip(zip, tmp, Charset.forName("IBM437")); }     // old names, not UTF-8
            String name = SaveManager.displayName(cr, uri).replaceFirst("(?i)\\.zip$", "");
            return install(tmp, name.replaceFirst("-\\d+-\\d[\\d-]*$", ""));                                    // Nexus adds -<mod>-<version>-<time>
        } catch (ZipException e) {
            return new Result(false, ctx.getString(R.string.mod_not_zip));
        } catch (Exception e) {
            return new Result(false, ctx.getString(R.string.mod_failed, String.valueOf(e.getMessage())));
        } finally {
            zip.delete();
            delete(tmp);
        }
    }

    Result addFolder(Uri tree) {
        File tmp = tmp();
        try {
            String id = DocumentsContract.getTreeDocumentId(tree);
            copyTree(tree, id, tmp, 0, new int[1]);
            String name = "mod";
            try (Cursor c = ctx.getContentResolver().query(DocumentsContract.buildDocumentUriUsingTree(tree, id),
                    new String[] { DocumentsContract.Document.COLUMN_DISPLAY_NAME }, null, null, null)) {
                if (c != null && c.moveToFirst() && c.getString(0) != null) name = c.getString(0);
            }
            return install(tmp, name);
        } catch (Exception e) {
            return new Result(false, ctx.getString(R.string.mod_failed, String.valueOf(e.getMessage())));
        } finally { delete(tmp); }
    }

    private File tmp() {
        File t = new File(mods, ".import");
        delete(t);
        t.mkdirs();
        return t;
    }

    private void unzip(File zip, File to, Charset names) throws IOException {
        String root = to.getCanonicalPath() + File.separator;
        int n = 0;
        try (ZipFile z = new ZipFile(zip, names)) {
            for (Enumeration<? extends ZipEntry> en = z.entries(); en.hasMoreElements(); ) {
                ZipEntry e = en.nextElement();
                String p = e.getName().replace('\\', '/');
                File f = new File(to, p);
                if (!(f.getCanonicalPath() + File.separator).startsWith(root)) throw new IOException(e.getName());      // "../": out of the folder
                if (e.isDirectory() || p.endsWith("/")) { f.mkdirs(); continue; }
                if (++n > MAX_FILES) throw new IOException(ctx.getString(R.string.mod_too_many));
                f.getParentFile().mkdirs();
                try (InputStream in = z.getInputStream(e); OutputStream out = new FileOutputStream(f)) { copy(in, out, to); }
            }
        }
    }

    private void copyTree(Uri tree, String id, File to, int depth, int[] n) throws IOException {
        if (depth > 12) return;
        ContentResolver cr = ctx.getContentResolver();
        try (Cursor c = cr.query(DocumentsContract.buildChildDocumentsUriUsingTree(tree, id), new String[] {
                DocumentsContract.Document.COLUMN_DOCUMENT_ID, DocumentsContract.Document.COLUMN_DISPLAY_NAME,
                DocumentsContract.Document.COLUMN_MIME_TYPE }, null, null, null)) {
            while (c != null && c.moveToNext()) {
                String name = c.getString(1);
                if (name == null || name.contains("/") || name.equals("..") || name.equals(".")) continue;
                File f = new File(to, name);
                if (DocumentsContract.Document.MIME_TYPE_DIR.equals(c.getString(2))) {
                    f.mkdirs();
                    copyTree(tree, c.getString(0), f, depth + 1, n);
                    continue;
                }
                if (++n[0] > MAX_FILES) throw new IOException(ctx.getString(R.string.mod_too_many));
                try (InputStream in = cr.openInputStream(DocumentsContract.buildDocumentUriUsingTree(tree, c.getString(0)));
                     OutputStream out = new FileOutputStream(f)) {
                    if (in != null) copy(in, out, to);
                }
            }
        }
    }

    /** Leaves 300 MB free, whatever the archive says about its sizes. */
    private void copy(InputStream in, OutputStream out, File disk) throws IOException {
        byte[] b = new byte[1 << 16];
        long since = 0;
        int k;
        boolean first = true;
        while ((k = in.read(b)) > 0) {
            if (first || (since += k) > 16 << 20) {
                if (GameImporter.freeBytes(disk) < 300L << 20) throw new IOException(ctx.getString(R.string.mod_no_space));
                first = false;
                since = 0;
            }
            out.write(b, 0, k);
        }
    }

    /** An archive can hold the mod itself, a folder with the mod, or several mods. */
    private Result install(File from, String name) throws IOException {
        List<File> roots = new ArrayList<>();
        findMods(from, 0, roots);
        if (roots.isEmpty()) return new Result(false, ctx.getString(hasDll(from) ? R.string.mod_only_dll : R.string.mod_nothing));
        StringBuilder done = new StringBuilder();
        boolean dll = false;
        for (File r : roots) {
            String n = clean(r.equals(from) ? name : r.getName());
            File on = new File(mods, n), off = new File(mods, "_" + n), old = new File(mods, ".old");
            boolean d = hasDll(r), wasOff = off.exists();
            dll |= d;
            File to = d || wasOff ? off : on;
            if (on.exists() && wasOff) throw new IOException(n);
            // the same name again is a new version of the mod: the old one goes only when the new one is in place
            delete(old);
            if (on.exists() && !on.renameTo(old) || wasOff && !off.renameTo(old)) throw new IOException(n);
            if (!r.renameTo(to)) { old.renameTo(wasOff ? off : on); throw new IOException(n); }
            delete(old);
            if (done.length() > 0) done.append(", ");
            done.append(title(to));
        }
        return new Result(true, ctx.getString(dll ? R.string.mod_added_dll : R.string.mod_added, done));
    }

    private static void findMods(File dir, int depth, List<File> out) {
        File[] fs = dir.listFiles();
        if (fs == null) return;
        for (File f : fs) if (f.isDirectory() && GAME_FOLDERS.contains(f.getName().toLowerCase(Locale.ROOT))) { out.add(dir); return; }
        if (depth < 4) for (File f : fs) if (f.isDirectory()) findMods(f, depth + 1, out);
    }

    /** Mods with a DLL need a loader on Windows: that part does nothing here. */
    private static boolean hasDll(File dir) {
        File[] fs = dir.listFiles();
        if (fs != null) for (File f : fs) {
            String n = f.getName().toLowerCase(Locale.ROOT);
            if (f.isDirectory() ? !GAME_FOLDERS.contains(n) && hasDll(f) : n.endsWith(".dll") || n.endsWith(".asi")) return true;
        }
        return false;
    }

    private static File child(File dir, String name) {
        File[] fs = dir.listFiles();
        if (fs != null) for (File f : fs) if (f.isFile() && f.getName().equalsIgnoreCase(name)) return f;
        return null;
    }

    /** The game gets the folder on its command line, which is split at spaces. */
    static String clean(String name) {
        String s = name.replaceAll("[^A-Za-z0-9.-]+", "_").replaceAll("^[_.]+|[_.]+$", "");
        if (s.length() > 60) s = s.substring(0, 60);
        return s.isEmpty() ? "mod_" + Integer.toHexString(name.hashCode()) : s;
    }
}
