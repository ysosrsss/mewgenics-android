package ch.plum.mewgenics;

import android.content.ContentResolver;
import android.content.Context;
import android.database.Cursor;
import android.net.Uri;
import android.os.StatFs;
import android.provider.DocumentsContract;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.security.MessageDigest;
import java.util.ArrayList;
import java.util.List;
import java.util.Locale;

/**
 * Copies the player's own Mewgenics installation (Steam folder) into the app's storage.
 *
 * The APK carries no game data. Mewgenics.exe is always copied. resources.gpak is kept if it is there already with the same
 * size and the same date: a game update can leave the size as it was. Both take their place at the end, together, so an
 * import that stops half way leaves the old version whole.
 */
final class GameImporter {
    static final String EXE_SHA256 = "4127cd6a792ae528bca6f65a8873dd61789591937d87656c2b586a5e30eb77ea";

    interface Progress { void update(String file, long done, long total, long bytesPerSecond); }

    static final class Result {
        final boolean ok; final String message;
        Result(boolean ok, String message) { this.ok = ok; this.message = message; }
    }

    private final Context ctx;
    private final ContentResolver cr;
    private final File dest;
    private final Progress progress;
    private volatile boolean cancelled;
    private long done, total, t0, lastUi;
    private final byte[] buf = new byte[1 << 20];

    GameImporter(Context ctx, ContentResolver cr, File dest, Progress progress) {
        this.ctx = ctx; this.cr = cr; this.dest = dest; this.progress = progress;
    }
    void cancel() { cancelled = true; }

    static boolean wanted(String name) {
        String l = name.toLowerCase(Locale.ROOT);
        return l.equals("mewgenics.exe") || l.equals("resources.gpak");
    }

    static boolean installed(File dir) {
        return new File(dir, "Mewgenics.exe").isFile() && new File(dir, "resources.gpak").isFile();
    }

    static boolean isPe32Plus(File f) {
        try (java.io.RandomAccessFile rf = new java.io.RandomAccessFile(f, "r")) {
            if (rf.length() < 0x100) return false;
            if (rf.readUnsignedByte() != 'M' || rf.readUnsignedByte() != 'Z') return false;
            rf.seek(0x3c);
            int pe = Integer.reverseBytes(rf.readInt());
            if (pe < 0 || pe + 26 > rf.length()) return false;
            rf.seek(pe);
            if (rf.readUnsignedByte() != 'P' || rf.readUnsignedByte() != 'E' || rf.readUnsignedByte() != 0 || rf.readUnsignedByte() != 0) return false;
            rf.seek(pe + 24);
            int magic = rf.readUnsignedByte() | (rf.readUnsignedByte() << 8);
            return magic == 0x20b;
        } catch (IOException e) {
            return false;
        }
    }

    static String sha256(File f) throws IOException {
        try (InputStream in = new FileInputStream(f)) {
            MessageDigest md = MessageDigest.getInstance("SHA-256");
            byte[] b = new byte[1 << 16]; int n;
            while ((n = in.read(b)) > 0) md.update(b, 0, n);
            StringBuilder sb = new StringBuilder();
            for (byte x : md.digest()) sb.append(String.format(Locale.ROOT, "%02x", x));
            return sb.toString();
        } catch (java.security.NoSuchAlgorithmException e) { throw new IOException(e); }
    }

    static long freeBytes(File dir) {
        dir.mkdirs();
        return new StatFs(dir.getAbsolutePath()).getAvailableBytes();
    }

    private static final class Doc { String id, name; long size, modified; }

    /** Files directly in the picked folder, or in a sub folder named like the game. */
    private List<Doc> list(Uri tree, String docId, int depth, List<Doc> out) {
        Uri children = DocumentsContract.buildChildDocumentsUriUsingTree(tree, docId);
        try (Cursor c = cr.query(children, new String[] {
                DocumentsContract.Document.COLUMN_DOCUMENT_ID, DocumentsContract.Document.COLUMN_DISPLAY_NAME,
                DocumentsContract.Document.COLUMN_MIME_TYPE, DocumentsContract.Document.COLUMN_SIZE,
                DocumentsContract.Document.COLUMN_LAST_MODIFIED }, null, null, null)) {
            if (c == null) return out;
            while (c.moveToNext()) {
                String id = c.getString(0), name = c.getString(1), mime = c.getString(2);
                if (DocumentsContract.Document.MIME_TYPE_DIR.equals(mime)) {
                    if (depth < 2) list(tree, id, depth + 1, out);
                } else if (wanted(name)) {
                    Doc d = new Doc(); d.id = id; d.name = name; d.size = c.isNull(3) ? 0 : c.getLong(3);
                    d.modified = c.isNull(4) ? 0 : c.getLong(4);
                    out.add(d);
                }
            }
        }
        return out;
    }

    Result importTree(Uri tree) {
        try {
            List<Doc> files = list(tree, DocumentsContract.getTreeDocumentId(tree), 0, new ArrayList<>());
            Doc exe = null, gpak = null;
            for (Doc d : files) {
                if (d.name.equalsIgnoreCase("Mewgenics.exe") && exe == null) exe = d;
                if (d.name.equalsIgnoreCase("resources.gpak") && gpak == null) gpak = d;
            }
            if (exe == null || gpak == null)
                return new Result(false, ctx.getString(R.string.imp_missing_files));
            total = exe.size + gpak.size;
            File exeOut = new File(dest, "Mewgenics.exe"), gpakOut = new File(dest, "resources.gpak");
            File exePart = part(exeOut), gpakPart = part(gpakOut);
            exePart.delete();
            gpakPart.delete();                                   // left by an import that was stopped
            boolean keepGpak = same(gpakOut, gpak);
            long need = exe.size + (keepGpak ? 0 : gpak.size);
            if (need > freeBytes(dest) - (300L << 20))
                return new Result(false, ctx.getString(R.string.imp_no_space, need / 1e9, freeBytes(dest) / 1e9));
            t0 = System.nanoTime(); done = 0;
            try {
                copy(tree, exe, exePart);                        // exe first: a wrong build stops early
                if (BuildConfig.LAZY_JIT) {
                    if (!isPe32Plus(exePart)) return new Result(false, ctx.getString(R.string.imp_bad_pe));
                } else {
                    String h = sha256(exePart);
                    if (!h.equals(EXE_SHA256)) return new Result(false, ctx.getString(R.string.imp_wrong_build,
                            h.substring(0, 12), EXE_SHA256.substring(0, 12)));
                }
                if (keepGpak) { done += gpak.size; tick(gpak.name); }
                else { copy(tree, gpak, gpakPart); replace(gpakPart, gpakOut); }
                replace(exePart, exeOut);
            } finally { exePart.delete(); gpakPart.delete(); }
            return new Result(true, ctx.getString(R.string.imp_done, total / 1e9));
        } catch (Exception e) {
            return new Result(false, ctx.getString(R.string.imp_failed, e.getMessage()));
        }
    }

    private static File part(File f) { return new File(f.getPath() + ".part"); }

    /** copy() gives the file the date of the original; some storage only keeps even seconds. */
    private static boolean same(File f, Doc d) {
        return f.isFile() && f.length() == d.size && d.modified > 0 && Math.abs(f.lastModified() - d.modified) <= 2000;
    }

    private void copy(Uri tree, Doc d, File part) throws IOException {
        dest.mkdirs();
        try (InputStream in = cr.openInputStream(DocumentsContract.buildDocumentUriUsingTree(tree, d.id));
             OutputStream o = new FileOutputStream(part)) {
            int k;
            while ((k = in.read(buf)) > 0) {
                if (cancelled) throw new IOException(ctx.getString(R.string.imp_cancelled));
                o.write(buf, 0, k); done += k; tick(d.name);
            }
        }
        if (d.size > 0 && part.length() != d.size) throw new IOException(ctx.getString(R.string.imp_cannot_write, part));
        if (d.modified > 0) part.setLastModified(d.modified);
    }

    private void replace(File part, File out) throws IOException {
        if (!part.renameTo(out)) { out.delete(); if (!part.renameTo(out)) throw new IOException(ctx.getString(R.string.imp_cannot_write, out)); }
    }

    private void tick(String rel) {
        long now = System.nanoTime();
        if (now - lastUi < 200_000_000L && done < total) return;
        lastUi = now;
        double s = (now - t0) / 1e9;
        progress.update(rel, done, total, s > 0.5 ? (long) (done / s) : 0);
    }
}
