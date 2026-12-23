package ch.plum.mewgenics;

import android.util.Log;

import java.io.File;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.StandardCopyOption;
import java.util.Locale;

/** The game's own settings.txt ("key value" lines): the two values the start menu shows and changes before the game runs.
 *  After MewDroid Duo (espi0207). */
final class GameSettings {
    static final String LANGUAGE = "current_language", FRAME_CAP = "framerate_cap";
    /** The game's language codes, and each language's own name. */
    static final String[] CODES = { "en", "sp", "fr", "de", "it", "pt-br", "ru", "ko", "ja", "zh-cn" };
    static final String[] NAMES = { "English", "Español", "Français", "Deutsch", "Italiano", "Português (Brasil)",
            "Русский", "한국어", "日本語", "简体中文" };
    private static final String DEFAULT_CAP = "60";

    private GameSettings() { }

    static File file(File userDir) {
        return new File(userDir, "pref/Glaiel Games/Mewgenics/" + SaveManager.STEAM_ID + "/settings.txt");
    }

    /** null: the game has not written it yet */
    static String get(File userDir, String key) {
        File f = file(userDir);
        if (!f.isFile()) return null;
        try {
            for (String l : read(f).split("\r?\n"))
                if (l.startsWith(key + " ")) return l.substring(key.length() + 1).trim();
        } catch (IOException e) { Log.w("Mewgenics", "settings.txt: " + e); }
        return null;
    }

    /** Sets one value and leaves every other line alone. The file is replaced only once the new one is complete, and never if
     *  it is there but cannot be read: the rest of it would be lost. */
    static boolean put(File userDir, String key, String value) {
        File f = file(userDir);
        try {
            String txt = Files.notExists(f.toPath()) ? "" : read(f);
            String eol = txt.contains("\r\n") ? "\r\n" : "\n", line = key + " " + value;
            StringBuilder out = new StringBuilder();
            boolean found = false;
            for (String l : txt.isEmpty() ? new String[0] : txt.split("\r?\n")) {
                if (l.startsWith(key + " ")) { l = line; found = true; }
                out.append(l).append(eol);
            }
            if (!found) out.append(line).append(eol);
            File dir = f.getParentFile();
            if (!dir.isDirectory() && !dir.mkdirs()) throw new IOException("cannot create " + dir);
            File tmp = new File(dir, "settings.txt.tmp");
            Files.write(tmp.toPath(), out.toString().getBytes(StandardCharsets.ISO_8859_1));
            Files.move(tmp.toPath(), f.toPath(), StandardCopyOption.REPLACE_EXISTING);
            return true;
        } catch (IOException e) {
            Log.w("Mewgenics", "settings.txt: " + e);
            return false;
        }
    }

    /** The game's frame rate limit, "0" = none; before its first run, the one it will start with. */
    static String frameCap(File userDir) {
        String v = get(userDir, FRAME_CAP);
        return v != null && !v.isEmpty() ? v : DEFAULT_CAP;
    }

    /** The game's language; before its first run, the device's if the game has it. */
    static String language(File userDir) {
        String v = get(userDir, LANGUAGE);
        if (v != null && !v.isEmpty()) return v;
        String l = Locale.getDefault().getLanguage();
        switch (l) {
            case "es": return "sp";
            case "pt": return "pt-br";
            case "zh": return "zh-cn";
            default: for (String c : CODES) if (c.equals(l)) return c;
        }
        return "en";
    }

    /** Before its first run the game has no settings: it starts with what the menu shows. Without prev_steam_language it
     *  would take Steam's language (always English here, see steam.c) for a change and drop the chosen one. */
    static void prepare(File userDir) {
        if (get(userDir, LANGUAGE) == null) put(userDir, LANGUAGE, language(userDir));
        if (get(userDir, FRAME_CAP) == null) put(userDir, FRAME_CAP, frameCap(userDir));
        if (get(userDir, "prev_steam_language") == null) put(userDir, "prev_steam_language", "en");
    }

    static String name(String code) {
        for (int i = 0; i < CODES.length; i++) if (CODES[i].equals(code)) return NAMES[i];
        return code;
    }

    /** One char per byte, so that whatever the game wrote comes back unchanged. */
    private static String read(File f) throws IOException {
        return new String(Files.readAllBytes(f.toPath()), StandardCharsets.ISO_8859_1);
    }
}
