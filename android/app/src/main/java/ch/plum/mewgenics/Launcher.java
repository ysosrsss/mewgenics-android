package ch.plum.mewgenics;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Intent;
import android.content.SharedPreferences;
import android.graphics.Color;
import android.graphics.Typeface;
import android.net.Uri;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.util.TypedValue;
import android.view.View;
import android.view.ViewGroup;
import android.widget.Button;
import android.widget.CheckBox;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.RadioButton;
import android.widget.RadioGroup;
import android.widget.ScrollView;
import android.widget.TextView;

import java.io.File;

/** Start screen: game data import, PC save import/export, display & touch options, and launch. */
public class Launcher extends Activity {
    private static final int PICK_FOLDER = 1;
    private static final int PICK_SAVE_IMPORT = 2;
    private static final int PICK_SAVE_EXPORT = 3;
    private static final int PICK_EXPORT_LOG = 4;
    private static final int PICK_MOD_ZIP = 5;
    private static final int PICK_MOD_FOLDER = 6;
    private static final int PICK_ICON = 7;

    static final String PREFS = "mewgenics";
    static final String PREF_FULL_RES = "full_res";          // legacy boolean
    static final String PREF_RENDER_MODE = "render_mode";    // 3 = 960p Low, 0 = 1280p Perf, 1 = 1920p Std, 2 = Native
    static final String PREF_TOUCH_PILL = "touch_pill";      // floating R / M helper pill
    static final String PREF_PILL_X = "pill_x";
    static final String PREF_PILL_Y = "pill_y";

    private TextView status, saveStatus;
    private ProgressBar bar;
    private Button play, importBtn, clearJitBtn, importSaveBtn, exportSaveBtn, copyLogBtn, exportLogBtn, addModBtn;
    private LinearLayout modList;
    private RadioGroup fpsGroup;
    private Button langBtn;
    private static final String[] CAPS = { "30", "60", "0" };
    private GameImporter importer;
    private int pendingExportSlot = 0;
    private boolean gameLaunched = false, preparing = false, addingMod = false;
    private final Handler ui = new Handler(Looper.getMainLooper());

    /** Where the game data is imported to (Launcher import, USB copy). */
    static File importDir(Activity a) { return new File(a.getExternalFilesDir(null), "game"); }
    /** Where Plum Hub's store puts the app's companion files (its OBB folder). */
    static File obbDir(Activity a) { return a.getObbDir(); }
    /** The game data the game runs from: the imported copy, else the Plum Hub download. */
    static File gameDir(Activity a) {
        File imp = importDir(a);
        if (GameImporter.installed(imp)) return imp;
        File obb = obbDir(a);
        if (obb != null && GameImporter.installed(obb)) return obb;
        return imp;
    }
    static File userDir(Activity a) { return new File(a.getExternalFilesDir(null), "user"); }

    static int getRenderMode(SharedPreferences prefs) {
        if (prefs.contains(PREF_RENDER_MODE)) return prefs.getInt(PREF_RENDER_MODE, 1);
        return prefs.getBoolean(PREF_FULL_RES, false) ? 2 : 1;
    }

    private int dp(int v) { return (int) TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_DIP, v, getResources().getDisplayMetrics()); }

    /** Android may close the app while the file picker is open: without the slot, the export would take slot 1. */
    @Override protected void onSaveInstanceState(Bundle out) {
        super.onSaveInstanceState(out);
        out.putInt("exportSlot", pendingExportSlot);
    }

    @Override protected void onCreate(Bundle b) {
        super.onCreate(b);
        if (b != null) pendingExportSlot = b.getInt("exportSlot");
        // Relaunched from the home screen while the game runs further up the same task: show the game.
        if (!isTaskRoot() && Intent.ACTION_MAIN.equals(getIntent().getAction())
                && getIntent().hasCategory(Intent.CATEGORY_LAUNCHER)) {
            finish();
            return;
        }
        importDir(this).mkdirs();
        userDir(this).mkdirs();

        SharedPreferences prefs = getSharedPreferences(PREFS, MODE_PRIVATE);

        LinearLayout col = new LinearLayout(this);
        col.setOrientation(LinearLayout.VERTICAL);
        col.setPadding(dp(28), dp(24), dp(28), dp(28));
        col.setBackgroundColor(Color.rgb(24, 18, 30));

        TextView title = new TextView(this);
        title.setText("MEWGENICS");
        title.setTextColor(Color.rgb(255, 214, 120));
        title.setTextSize(TypedValue.COMPLEX_UNIT_SP, 32);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        col.addView(title);

        TextView sub = new TextView(this);
        sub.setText(getString(BuildConfig.LAZY_JIT ? R.string.subtitle_lazy : R.string.subtitle_aot, BuildConfig.VERSION_NAME));
        sub.setTextColor(Color.rgb(190, 180, 200));
        sub.setPadding(0, 0, 0, dp(16));
        col.addView(sub);

        status = new TextView(this);
        status.setTextColor(Color.rgb(230, 230, 235));
        status.setTextSize(TypedValue.COMPLEX_UNIT_SP, 15);
        status.setPadding(0, 0, 0, dp(8));
        col.addView(status);

        bar = new ProgressBar(this, null, android.R.attr.progressBarStyleHorizontal);
        bar.setMax(1000);
        bar.setVisibility(View.GONE);
        col.addView(bar, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, dp(14)));

        LinearLayout row = new LinearLayout(this);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setPadding(0, dp(10), 0, 0);
        play = new Button(this);
        play.setText(R.string.btn_play);
        play.setOnClickListener(v -> startGame());
        importBtn = new Button(this);
        importBtn.setText(R.string.btn_import_data);
        importBtn.setOnClickListener(v -> pickFolder());
        row.addView(play);
        row.addView(importBtn);
        if (BuildConfig.LAZY_JIT) {
            clearJitBtn = new Button(this);
            clearJitBtn.setText(R.string.btn_clear_jit);
            clearJitBtn.setOnClickListener(v -> clearJitCache());
            row.addView(clearJitBtn);
        }
        col.addView(row);

        // --- PC Save Import / Export ---
        TextView saveHdr = sectionHeader(getString(R.string.hdr_saves));
        col.addView(saveHdr);

        saveStatus = new TextView(this);
        saveStatus.setTextColor(Color.rgb(205, 200, 215));
        saveStatus.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13);
        saveStatus.setPadding(0, dp(2), 0, dp(8));
        col.addView(saveStatus);

        LinearLayout saveRow = new LinearLayout(this);
        saveRow.setOrientation(LinearLayout.HORIZONTAL);
        importSaveBtn = new Button(this);
        importSaveBtn.setText(R.string.btn_import_save);
        importSaveBtn.setOnClickListener(v -> pickSaveImport());
        exportSaveBtn = new Button(this);
        exportSaveBtn.setText(R.string.btn_export_save);
        exportSaveBtn.setOnClickListener(v -> pickSaveExportSlot());
        saveRow.addView(importSaveBtn);
        saveRow.addView(exportSaveBtn);
        col.addView(saveRow);

        // --- Mods ---
        col.addView(sectionHeader(getString(R.string.hdr_mods)));
        modList = new LinearLayout(this);
        modList.setOrientation(LinearLayout.VERTICAL);
        col.addView(modList);
        addModBtn = new Button(this);
        addModBtn.setText(R.string.btn_add_mod);
        addModBtn.setOnClickListener(v -> new AlertDialog.Builder(this)
                .setTitle(R.string.btn_add_mod)
                .setItems(new String[] { getString(R.string.mod_from_zip), getString(R.string.mod_from_folder) }, (d, which) -> pickMod(which == 0))
                .setNegativeButton(R.string.btn_cancel, null)
                .show());
        col.addView(addModBtn, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        // --- Render Resolution (4-tier: 960px Low for Adreno 610/Mali-G57 up to Native) ---
        TextView gfxHdr = sectionHeader(getString(R.string.hdr_render_res));
        col.addView(gfxHdr);

        RadioGroup resGroup = new RadioGroup(this);
        resGroup.setOrientation(LinearLayout.VERTICAL);
        final int[] resModes = { 3, 0, 1, 2 };
        String[] resLabels = {
            getString(R.string.res_low),
            getString(R.string.res_perf),
            getString(R.string.res_std),
            getString(R.string.res_full)
        };
        int curMode = getRenderMode(prefs);
        int checkedId = 1000 + 1;
        for (int i = 0; i < resLabels.length; i++) {
            RadioButton rb = new RadioButton(this);
            rb.setId(1000 + i);
            rb.setText(resLabels[i]);
            rb.setTextColor(Color.rgb(230, 230, 235));
            rb.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14);
            resGroup.addView(rb);
            if (resModes[i] == curMode) checkedId = 1000 + i;
        }
        resGroup.check(checkedId);
        resGroup.setOnCheckedChangeListener((g, id) -> {
            int idx = Math.max(0, Math.min(resModes.length - 1, id - 1000));
            int mode = resModes[idx];
            prefs.edit().putInt(PREF_RENDER_MODE, mode).putBoolean(PREF_FULL_RES, mode == 2).apply();
        });
        col.addView(resGroup);

        // --- Frame rate limit and language: the game's own settings, see GameSettings ---
        col.addView(sectionHeader(getString(R.string.hdr_fps)));
        fpsGroup = new RadioGroup(this);
        int[] capLabels = { R.string.fps_30, R.string.fps_60, R.string.fps_none };
        for (int i = 0; i < CAPS.length; i++) {
            final String cap = CAPS[i];
            RadioButton rb = new RadioButton(this);
            rb.setId(2000 + i);
            rb.setText(capLabels[i]);
            rb.setTextColor(Color.rgb(230, 230, 235));
            rb.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14);
            rb.setOnClickListener(v -> setGameSetting(GameSettings.FRAME_CAP, cap));
            fpsGroup.addView(rb);
        }
        col.addView(fpsGroup);

        col.addView(sectionHeader(getString(R.string.hdr_language)));
        langBtn = new Button(this);
        langBtn.setAllCaps(false);
        langBtn.setOnClickListener(v -> {
            int now = java.util.Arrays.asList(GameSettings.CODES).indexOf(GameSettings.language(userDir(this)));
            new AlertDialog.Builder(this)
                    .setTitle(R.string.hdr_language)
                    .setSingleChoiceItems(GameSettings.NAMES, now, (d, which) -> {
                        d.dismiss();
                        setGameSetting(GameSettings.LANGUAGE, GameSettings.CODES[which]);
                    })
                    .setNegativeButton(R.string.btn_cancel, null)
                    .show();
        });
        col.addView(langBtn, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        // --- An icon of the player's choice on the home screen ---
        col.addView(sectionHeader(getString(R.string.hdr_icon)));
        TextView iconHelp = new TextView(this);
        iconHelp.setText(R.string.icon_help);
        iconHelp.setTextColor(Color.rgb(205, 200, 215));
        iconHelp.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13);
        iconHelp.setPadding(0, dp(2), 0, dp(4));
        col.addView(iconHelp);
        Button iconBtn = new Button(this);
        iconBtn.setText(R.string.btn_icon);
        iconBtn.setOnClickListener(v -> new AlertDialog.Builder(this)
                .setTitle(R.string.btn_icon)
                .setItems(new String[] { getString(R.string.icon_from_game), getString(R.string.icon_from_picture) }, (d, which) -> {
                    if (which == 0) setIcon(null);
                    else startActivityForResult(new Intent(Intent.ACTION_OPEN_DOCUMENT)
                            .addCategory(Intent.CATEGORY_OPENABLE).setType("image/*"), PICK_ICON);
                })
                .setNegativeButton(R.string.btn_cancel, null)
                .show());
        col.addView(iconBtn, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        // --- Touch Mouse Helper Pill ---
        TextView touchHdr = sectionHeader(getString(R.string.hdr_touch));
        col.addView(touchHdr);

        CheckBox touchPill = new CheckBox(this);
        touchPill.setText(R.string.touch_pill_label);
        touchPill.setTextColor(Color.rgb(230, 230, 235));
        touchPill.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14);
        touchPill.setChecked(prefs.getBoolean(PREF_TOUCH_PILL, true));
        touchPill.setOnCheckedChangeListener((v, on) ->
                prefs.edit().putBoolean(PREF_TOUCH_PILL, on).apply());
        col.addView(touchPill);

        TextView touchHelp = new TextView(this);
        touchHelp.setTextColor(Color.rgb(175, 168, 190));
        touchHelp.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
        touchHelp.setPadding(dp(4), dp(4), 0, 0);
        touchHelp.setText(R.string.touch_help);
        col.addView(touchHelp);

        // --- Diagnostics (Copy Log + Export Log for GitHub) ---
        TextView diagHdr = sectionHeader(getString(R.string.hdr_diagnostics));
        col.addView(diagHdr);

        LinearLayout logRow = new LinearLayout(this);
        logRow.setOrientation(LinearLayout.HORIZONTAL);
        copyLogBtn = new Button(this);
        copyLogBtn.setText(R.string.btn_copy_log);
        copyLogBtn.setOnClickListener(v -> copyDiagnosticLog());
        exportLogBtn = new Button(this);
        exportLogBtn.setText(R.string.btn_export_log);
        exportLogBtn.setOnClickListener(v -> exportDiagnosticLog());
        logRow.addView(copyLogBtn);
        LinearLayout.LayoutParams elp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        elp.leftMargin = dp(8);
        logRow.addView(exportLogBtn, elp);
        col.addView(logRow);

        TextView help = new TextView(this);
        help.setTextColor(Color.rgb(150, 142, 165));
        help.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
        help.setPadding(0, dp(16), 0, 0);
        help.setText(getString(R.string.help_footer,
                importDir(this).getAbsolutePath(),
                obbDir(this) != null ? obbDir(this).getAbsolutePath() : "Android/obb/" + getPackageName()));
        col.addView(help);

        ScrollView sv = new ScrollView(this);
        sv.setFillViewport(true);
        sv.setBackgroundColor(Color.rgb(24, 18, 30));
        sv.addView(col);
        setContentView(sv);
        refresh();
    }

    /** picture null: the icon of the player's own Mewgenics.exe */
    private void setIcon(Uri picture) {
        int msg;
        File exe = new File(gameDir(this), "Mewgenics.exe");
        if (picture == null && !exe.isFile()) msg = R.string.icon_no_game;
        else try {
            msg = GameIcon.pin(this, picture == null ? GameIcon.fromExe(exe) : GameIcon.fromPicture(getContentResolver(), picture), picture == null);
        } catch (java.io.IOException | RuntimeException e) {
            android.util.Log.w("Mewgenics", "icon: " + e);
            msg = R.string.icon_failed;
        }
        if (msg != 0) android.widget.Toast.makeText(this, msg, android.widget.Toast.LENGTH_LONG).show();
    }

    private void setGameSetting(String key, String value) {
        if (!GameSettings.put(userDir(this), key, value)) android.widget.Toast.makeText(this, R.string.settings_failed, android.widget.Toast.LENGTH_LONG).show();
        refreshGameSettings();
    }

    /** Read again after every return: the game writes the file too. A limit the menu does not offer leaves no choice ticked. */
    private void refreshGameSettings() {
        int i = java.util.Arrays.asList(CAPS).indexOf(GameSettings.frameCap(userDir(this)));
        if (i < 0) fpsGroup.clearCheck(); else fpsGroup.check(2000 + i);
        langBtn.setText(GameSettings.name(GameSettings.language(userDir(this))));
    }

    private void refreshMods() {
        modList.removeAllViews();
        Mods mods = new Mods(this, gameDir(this));
        java.util.List<Mods.Mod> all = mods.list();
        TextView note = new TextView(this);
        note.setText(all.isEmpty() ? R.string.mods_none : R.string.mods_note);
        note.setTextColor(Color.rgb(205, 200, 215));
        note.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13);
        note.setPadding(0, dp(2), 0, dp(4));
        modList.addView(note);
        for (Mods.Mod m : all) {
            LinearLayout row = new LinearLayout(this);
            row.setGravity(android.view.Gravity.CENTER_VERTICAL);
            CheckBox on = new CheckBox(this);
            on.setText(m.dll ? getString(R.string.mod_has_dll, m.title) : m.title);
            on.setTextColor(Color.rgb(230, 230, 235));
            on.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14);
            on.setChecked(m.on);
            on.setOnCheckedChangeListener((v, checked) -> {
                if (!mods.setOn(m, checked)) status.setText(getString(R.string.mod_failed, m.dir.getName()));
                modList.post(this::refreshMods);
            });
            row.addView(on, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));
            Button del = new Button(this);
            del.setText(R.string.btn_delete);
            del.setOnClickListener(v -> new AlertDialog.Builder(this)
                    .setMessage(getString(R.string.mod_delete_ask, m.title))
                    .setPositiveButton(R.string.btn_delete, (d, w) -> { Mods.delete(m.dir); refreshMods(); })
                    .setNegativeButton(R.string.btn_cancel, null)
                    .show());
            row.addView(del);
            modList.addView(row);
        }
    }

    private void pickMod(boolean zip) {
        Intent i = new Intent(zip ? Intent.ACTION_OPEN_DOCUMENT : Intent.ACTION_OPEN_DOCUMENT_TREE);
        if (zip) i.addCategory(Intent.CATEGORY_OPENABLE).setType("*/*");
        startActivityForResult(i, zip ? PICK_MOD_ZIP : PICK_MOD_FOLDER);
    }

    private void addMod(Uri uri, boolean zip) {
        addModBtn.setEnabled(false);
        play.setEnabled(false);              // the game reads the folder when it starts
        status.setText(R.string.mod_adding);
        addingMod = true;
        new Thread(() -> {
            Mods mods = new Mods(this, gameDir(this));
            Mods.Result r = zip ? mods.addZip(uri) : mods.addFolder(uri);
            ui.post(() -> {
                addingMod = false;
                addModBtn.setEnabled(true);
                refresh();
                status.setText(r.message);
            });
        }, "mod-import").start();
    }

    private TextView sectionHeader(String text) {
        TextView tv = new TextView(this);
        tv.setText(text);
        tv.setTextColor(Color.rgb(255, 214, 120));
        tv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 15);
        tv.setTypeface(Typeface.DEFAULT_BOLD);
        tv.setPadding(0, dp(16), 0, dp(4));
        return tv;
    }

    @Override protected void onResume() {
        super.onResume();
        if (play != null && importer == null && !addingMod) refresh();
        if (play != null && (preparing || Prepare.running())) watchPrepare();
    }

    @Override protected void onPause() {
        super.onPause();
        ui.removeCallbacks(prepareTick);
    }

    /** First start (or a new game file / code format): translate the game, then start it. */
    private void watchPrepare() {
        preparing = true;
        play.setEnabled(false);
        importBtn.setEnabled(false);
        if (clearJitBtn != null) clearJitBtn.setEnabled(false);
        bar.setVisibility(View.VISIBLE);
        getWindow().addFlags(android.view.WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        ui.removeCallbacks(prepareTick);
        ui.post(prepareTick);
    }

    private final Runnable prepareTick = new Runnable() {
        @Override public void run() {
            if (Prepare.running()) {
                int p = Prepare.progress();
                bar.setProgress(p);
                status.setText(getString(R.string.status_preparing, p / 10));
                ui.postDelayed(this, 250);
                return;
            }
            preparing = false;
            getWindow().clearFlags(android.view.WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
            bar.setVisibility(View.GONE);
            importBtn.setEnabled(true);
            refresh();
            launchGame();      // also after a failure: the game then translates as it goes, only slower
        }
    };

    private long jitCacheBytes() {
        File cacheDir = new File(userDir(this), "jit_cache");
        long total = 0;
        File[] cf = cacheDir.listFiles();
        if (cf != null) for (File f : cf) if (f.isFile()) total += f.length();
        return total;
    }

    private void clearJitCache() {
        File cacheDir = new File(userDir(this), "jit_cache");
        int removed = 0;
        File[] cf = cacheDir.listFiles();
        if (cf != null) for (File f : cf) if (f.isFile() && f.delete()) removed++;
        refresh();
        status.setText(getString(R.string.status_jit_cleared, removed));
    }

    private void refresh() {
        boolean ok = GameImporter.installed(gameDir(this));
        play.setEnabled(ok);
        long cacheBytes = BuildConfig.LAZY_JIT ? jitCacheBytes() : 0;
        if (clearJitBtn != null) clearJitBtn.setEnabled(cacheBytes > 0);
        if (ok) {
            File g = new File(gameDir(this), "resources.gpak");
            String src = getString(gameDir(this).equals(importDir(this)) ? R.string.source_imported : R.string.source_plum_hub);
            String msg = getString(R.string.status_data_found, g.length() / 1e9, src);
            if (BuildConfig.LAZY_JIT) {
                msg += "\n" + (cacheBytes > 0
                        ? getString(R.string.status_jit_cache_ready, cacheBytes / 1e6)
                        : getString(R.string.status_jit_first_run));
            }
            if (gameLaunched) {
                gameLaunched = false;
                String note = readCrashHint(new File(userDir(this), "runtime.log"));
                if (note != null) msg = msg + "\n⚠ " + note;
            }
            status.setText(msg);
        } else {
            status.setText(R.string.status_no_data);
        }
        if (saveStatus != null) saveStatus.setText(SaveManager.allSlotsSummary(this, userDir(this)));
        refreshGameSettings();
        refreshMods();
    }

    private String readCrashHint(File log) {
        if (!log.isFile() || log.length() == 0) return null;
        try (java.io.RandomAccessFile rf = new java.io.RandomAccessFile(log, "r")) {
            long len = rf.length();
            long start = Math.max(0, len - 8192);
            rf.seek(start);
            byte[] buf = new byte[(int) (len - start)];
            rf.readFully(buf);
            String tail = new String(buf, java.nio.charset.StandardCharsets.UTF_8);
            if (tail.contains("[android] exit 0") || tail.contains("[proc] ExitProcess(0)")) return null;
            String[] lines = tail.split("\n");
            for (int i = lines.length - 1; i >= 0; i--) {
                String l = lines[i].trim();
                if (l.contains("FATAL:") || l.contains("cannot load")) {
                    return getString(R.string.crash_hint_fatal, l);
                }
            }
            return getString(R.string.crash_hint_unexpected);
        } catch (Exception ignored) {
            return null;
        }
    }

    private void startGame() {
        if (Prepare.needed(this)) {
            Prepare.start(this);
            watchPrepare();
        } else launchGame();
    }

    private void launchGame() {
        SharedPreferences prefs = getSharedPreferences(PREFS, MODE_PRIVATE);
        GameSettings.prepare(userDir(this));
        Intent i = new Intent(this, MewActivity.class);
        i.putExtra(PREF_RENDER_MODE, getRenderMode(prefs));
        i.putExtra(PREF_TOUCH_PILL, prefs.getBoolean(PREF_TOUCH_PILL, true));
        gameLaunched = true;
        startActivity(i);
    }

    private String buildDiagnosticHeader() {
        String abi = android.os.Build.SUPPORTED_ABIS.length > 0 ? android.os.Build.SUPPORTED_ABIS[0] : "?";
        int mode = getRenderMode(getSharedPreferences(PREFS, MODE_PRIVATE));
        String resLabel = mode == 3 ? "960px Low"
                : (mode == 0 ? "1280px Perf" : (mode == 2 ? "Full native" : "1920px Std"));
        return "=== Mewgenics Diagnostics ===\n"
                + "App: " + BuildConfig.VERSION_NAME + " (versionCode=" + BuildConfig.VERSION_CODE
                + ", mode=" + (BuildConfig.LAZY_JIT ? "Lazy JIT" : "AOT") + ")\n"
                + "Device: " + android.os.Build.MANUFACTURER + " " + android.os.Build.MODEL
                + " (Android " + android.os.Build.VERSION.RELEASE + ", SDK " + android.os.Build.VERSION.SDK_INT + ", ABI " + abi + ")\n"
                + "Render Resolution: " + resLabel + " | Frame limit: " + GameSettings.frameCap(userDir(this)) + " | Renderer: OpenGL ES 3.x (SDL3)\n"
                + "=============================\n";
    }

    private void copyDiagnosticLog() {
        String header = buildDiagnosticHeader();
        String body = LogExporter.readFilteredTail(new File(userDir(this), "runtime.log"), 100);
        android.content.ClipboardManager cm = (android.content.ClipboardManager) getSystemService(CLIPBOARD_SERVICE);
        if (cm != null) {
            cm.setPrimaryClip(android.content.ClipData.newPlainText("Mewgenics log", header + body));
        }
        status.setText(R.string.status_log_copied);
    }

    private void exportDiagnosticLog() {
        Intent i = LogExporter.createExportIntent("mewgenics");
        try {
            startActivityForResult(i, PICK_EXPORT_LOG);
        } catch (Exception e) {
            status.setText(getString(R.string.status_log_export_failed, String.valueOf(e.getMessage())));
        }
    }

    private void pickFolder() {
        Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE);
        startActivityForResult(i, PICK_FOLDER);
    }

    private void pickSaveImport() {
        Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        i.addCategory(Intent.CATEGORY_OPENABLE);
        i.setType("*/*");
        startActivityForResult(i, PICK_SAVE_IMPORT);
    }

    private void pickSaveExportSlot() {
        String[] items = new String[SaveManager.SLOT_FILES.length];
        for (int i = 0; i < items.length; i++) items[i] = SaveManager.slotSummary(this, userDir(this), i);
        new AlertDialog.Builder(this)
                .setTitle(R.string.dlg_export_title)
                .setItems(items, (d, which) -> {
                    File f = SaveManager.slotFile(userDir(this), which);
                    if (!f.isFile() || f.length() == 0) {
                        status.setText(getString(R.string.status_slot_empty, which + 1));
                        return;
                    }
                    pendingExportSlot = which;
                    Intent i = new Intent(Intent.ACTION_CREATE_DOCUMENT);
                    i.addCategory(Intent.CATEGORY_OPENABLE);
                    i.setType("application/octet-stream");
                    i.putExtra(Intent.EXTRA_TITLE, SaveManager.SLOT_FILES[which]);
                    startActivityForResult(i, PICK_SAVE_EXPORT);
                })
                .setNegativeButton(R.string.btn_cancel, null)
                .show();
    }

    private void askImportSlotAndRun(Uri srcUri) {
        String name = SaveManager.displayName(getContentResolver(), srcUri);
        int suggested = SaveManager.guessSlot(name);
        String[] items = new String[SaveManager.SLOT_FILES.length];
        for (int i = 0; i < items.length; i++) {
            items[i] = SaveManager.slotSummary(this, userDir(this), i) + (i == suggested ? "  ★" : "");
        }
        new AlertDialog.Builder(this)
                .setTitle(getString(R.string.dlg_import_title, name))
                .setItems(items, (d, which) -> {
                    status.setText(getString(R.string.status_importing_slot, which + 1));
                    new Thread(() -> {
                        SaveManager.Result r = SaveManager.importSave(this, getContentResolver(), srcUri, userDir(this), which);
                        ui.post(() -> {
                            refresh();
                            status.setText(r.message);
                        });
                    }, "save-import").start();
                })
                .setNegativeButton(R.string.btn_cancel, null)
                .show();
    }

    @Override protected void onActivityResult(int req, int res, Intent data) {
        super.onActivityResult(req, res, data);
        if (res != RESULT_OK || data == null || data.getData() == null) return;
        Uri uri = data.getData();
        if (req == PICK_EXPORT_LOG) {
            final String hdr = buildDiagnosticHeader();
            final File udir = userDir(this);
            status.setText(R.string.status_log_exporting);
            new Thread(() -> {
                try {
                    String content = LogExporter.buildFullExport(hdr, udir, "runtime.log");
                    long n = LogExporter.writeToUri(getContentResolver(), uri, content);
                    ui.post(() -> status.setText(getString(R.string.status_log_exported, Math.max(1L, (n + 1023L) / 1024L))));
                } catch (Exception e) {
                    ui.post(() -> status.setText(getString(R.string.status_log_export_failed, String.valueOf(e.getMessage()))));
                }
            }, "log-export").start();
            return;
        }
        if (req == PICK_MOD_ZIP || req == PICK_MOD_FOLDER) {
            addMod(uri, req == PICK_MOD_ZIP);
            return;
        }
        if (req == PICK_ICON) {
            setIcon(uri);
            return;
        }
        if (req == PICK_SAVE_IMPORT) {
            askImportSlotAndRun(uri);
            return;
        }
        if (req == PICK_SAVE_EXPORT) {
            int slot = pendingExportSlot;
            new Thread(() -> {
                SaveManager.Result r = SaveManager.exportSave(this, getContentResolver(), userDir(this), slot, uri);
                ui.post(() -> status.setText(r.message));
            }, "save-export").start();
            return;
        }
        if (req != PICK_FOLDER) return;
        play.setEnabled(false);
        importBtn.setEnabled(false);
        bar.setVisibility(View.VISIBLE);
        importer = new GameImporter(this, getContentResolver(), importDir(this), (file, done, total, bps) -> ui.post(() -> {
            bar.setProgress(total > 0 ? (int) (done * 1000 / total) : 0);
            String spd = bps > 0 ? getString(R.string.status_speed, bps / 1e6) : "";
            status.setText(getString(R.string.status_copying, file, done / 1e9, total / 1e9, spd));
        }));
        new Thread(() -> {
            GameImporter.Result r = importer.importTree(uri);
            ui.post(() -> {
                importer = null;
                bar.setVisibility(View.GONE);
                importBtn.setEnabled(true);
                refresh();
                if (!r.ok || !GameImporter.installed(gameDir(this))) status.setText(r.message);
                else status.setText(r.message + getString(R.string.status_ready_suffix));
            });
        }, "import").start();
    }
}
