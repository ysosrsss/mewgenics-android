package ch.plum.mewgenics;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.ShortcutInfo;
import android.content.pm.ShortcutManager;
import android.content.res.ColorStateList;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.ColorDrawable;
import android.graphics.drawable.Drawable;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.Icon;
import android.graphics.drawable.StateListDrawable;
import android.net.Uri;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowInsets;
import android.widget.Button;
import android.widget.CheckBox;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.RadioButton;
import android.widget.RadioGroup;
import android.widget.ScrollView;
import android.widget.Switch;
import android.widget.TextView;

import java.io.File;

/** Start screen: game data import, PC save import/export, display & touch options, and launch. */
class Launcher extends Activity {
    private static final int PICK_FOLDER = 1;
    private static final int PICK_SAVE_IMPORT = 2;
    private static final int PICK_SAVE_EXPORT = 3;
    private static final int PICK_EXPORT_LOG = 4;
    private static final int PICK_MOD_ZIP = 5;
    private static final int PICK_MOD_FOLDER = 6;

    static final String PREFS = "mewgenics";
    static final String PREF_FULL_RES = "full_res";          // legacy boolean
    static final String PREF_RENDER_MODE = "render_mode";    // 3 = 960p Low, 0 = 1280p Perf, 1 = 1920p Std, 2 = Native
    static final String PREF_TOUCH_PILL = "touch_pill";      // floating R / M helper pill
    static final String EXTRA_DIRECT = "direct";            // this start of the game came without the menu
    static final String PREF_SKIP_MENU = "skip_menu";        // the icon opens the game, not this menu
    static final String ACTION_MENU = "ch.plum.mewgenics.MENU";
    static final String PREF_PILL_X = "pill_x";
    static final String PREF_PILL_Y = "pill_y";

    private TextView status, saveStatus;
    private ProgressBar bar;
    private static final int BACK = Color.rgb(11, 9, 13), PANEL = Color.rgb(21, 18, 24), LINE = Color.rgb(43, 38, 48), EDGE = Color.rgb(87, 81, 94),
            DIM = Color.rgb(164, 157, 176), TEXT = Color.rgb(230, 230, 235), FOCUS = Color.rgb(255, 255, 255);
    private static final int PAGE_MAIN = 0, PAGE_MODS = 1, PAGE_MORE = 2, PAGE_LANGUAGE = 3;

    private Button play, importBtn, clearJitBtn, addModBtn;
    private TextView language, modStatus, fileStatus;
    private final Button[] fps = new Button[3];
    private final LinearLayout[] page = new LinearLayout[4];
    private final TextView[] languages = new TextView[GameSettings.CODES.length];
    private Switch iconSwitch;
    private View iconAgain;
    private boolean askedAway;
    private LinearLayout modList;
    private ScrollView right;
    private int shown = PAGE_MAIN;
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
        out.putInt("page", shown);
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
        publishMenuShortcut(prefs.getBoolean(PREF_SKIP_MENU, false));
        // "Open the game directly": not when the menu has something to say (nothing imported, first start, a crash)
        if (b == null && prefs.getBoolean(PREF_SKIP_MENU, false) && !ACTION_MENU.equals(getIntent().getAction())
                && GameImporter.installed(gameDir(this)) && !Prepare.running() && !Prepare.needed(this)
                && !lastStartFailed()) {
            launchGame(true);
            finish();
            return;
        }

        LinearLayout root = new LinearLayout(this);
        root.setBackgroundColor(BACK);
        root.setOnApplyWindowInsetsListener((v, in) -> {
            if (android.os.Build.VERSION.SDK_INT >= 30) {
                android.graphics.Insets i = in.getInsets(WindowInsets.Type.systemBars() | WindowInsets.Type.displayCutout());
                v.setPadding(i.left, i.top, i.right, i.bottom);
            } else v.setPadding(in.getSystemWindowInsetLeft(), in.getSystemWindowInsetTop(), in.getSystemWindowInsetRight(), in.getSystemWindowInsetBottom());
            return in;
        });
        root.addView(leftSide(), new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 0.38f));

        LinearLayout pages = column();
        pages.setPadding(dp(22), dp(4), dp(22), dp(8));
        for (int i = 0; i < page.length; i++) pages.addView(page[i] = column());
        mainPage(page[PAGE_MAIN], prefs);
        modsPage(page[PAGE_MODS]);
        morePage(page[PAGE_MORE], prefs);
        languagePage(page[PAGE_LANGUAGE]);

        right = new ScrollView(this);
        right.setBackground(shape(PANEL, LINE, 12));
        right.setClipToOutline(true);
        right.addView(pages);
        LinearLayout.LayoutParams rp = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 0.62f);
        rp.setMargins(0, dp(16), dp(20), dp(16));
        rp.gravity = Gravity.CENTER_VERTICAL;
        root.addView(right, rp);
        setContentView(root);
        root.setSystemUiVisibility(View.SYSTEM_UI_FLAG_FULLSCREEN | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION | View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY);

        show(b == null ? getIntent().getIntExtra("page", PAGE_MAIN) : b.getInt("page"));
        refresh();
    }

    // ---- left: the paw and Play

    private View leftSide() {
        // a phone lying down has 360 to 420 dp: Play and the lines below it must fit without scrolling
        boolean low = getResources().getConfiguration().screenHeightDp < 480;
        LinearLayout col = column();
        col.setGravity(Gravity.CENTER_VERTICAL);
        col.setPadding(dp(32), dp(12), dp(32), dp(12));

        int paw = dp(low ? 84 : 120);
        View mark = LoadingView.paw(this, paw, LoadingView.PAW);
        if (!GameIcon.on(this)) mark.setTranslationX(-paw * 0.11f);      // the drawing has some room on its left
        col.addView(mark, new LinearLayout.LayoutParams(paw, paw));
        TextView title = text("MEWGENICS", 32, LoadingView.CREAM);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        title.setMaxLines(1);
        title.setAutoSizeTextTypeUniformWithConfiguration(18, low ? 34 : 42, 1, TypedValue.COMPLEX_UNIT_SP);
        col.addView(title, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, dp(low ? 46 : 56)));
        col.addView(text(getString(R.string.subtitle, BuildConfig.VERSION_NAME), 13, DIM));

        play = new Button(this);
        play.setAllCaps(false);
        play.setTextSize(TypedValue.COMPLEX_UNIT_SP, 20);
        play.setTypeface(Typeface.DEFAULT_BOLD);
        play.setTextColor(BACK);
        play.setStateListAnimator(null);
        play.setBackground(states(shape(LoadingView.CREAM, 0, 9), shape(Color.rgb(196, 187, 170), 0, 9), shape(LoadingView.CREAM, FOCUS, 9)));
        play.setOnClickListener(v -> { if (GameImporter.installed(gameDir(this))) startGame(); else pickFolder(); });
        LinearLayout.LayoutParams pp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, dp(56));
        pp.topMargin = dp(16);
        col.addView(play, pp);

        bar = new ProgressBar(this, null, android.R.attr.progressBarStyleHorizontal);
        bar.setMax(1000);
        bar.setProgressTintList(ColorStateList.valueOf(LoadingView.CREAM));
        bar.setVisibility(View.GONE);
        col.addView(bar, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, dp(14)));

        status = text("", 13, TEXT);
        status.setPadding(0, dp(8), 0, 0);
        status.setAccessibilityLiveRegion(View.ACCESSIBILITY_LIVE_REGION_POLITE);
        col.addView(status);

        ScrollView sv = new ScrollView(this);
        sv.setFillViewport(true);
        sv.addView(col);
        return sv;
    }

    // ---- right: the pages

    private void mainPage(LinearLayout p, SharedPreferences prefs) {
        // Frame rate limit and language are the game's own settings, see GameSettings
        int[] capLabels = { R.string.fps_30, R.string.fps_60, R.string.fps_none };
        for (int i = 0; i < CAPS.length; i++) {
            final String cap = CAPS[i];
            fps[i] = button(capLabels[i], v -> setGameSetting(GameSettings.FRAME_CAP, cap));
        }
        row(p, R.string.hdr_fps, text(getString(R.string.fps_help), 12.5f, DIM), null, fps);

        language = text("", 15, LoadingView.CREAM);
        row(p, R.string.hdr_language, null, v -> show(PAGE_LANGUAGE), language, arrow());

        saveStatus = text("", 12.5f, DIM);
        row(p, R.string.hdr_saves, saveStatus, null,
                button(R.string.btn_import, v -> pickSaveImport()), button(R.string.btn_export, v -> pickSaveExportSlot()));

        modStatus = text("", 12.5f, DIM);
        row(p, R.string.hdr_mods, modStatus, v -> show(PAGE_MODS), arrow());

        Switch direct = toggle(prefs.getBoolean(PREF_SKIP_MENU, false));
        direct.setOnCheckedChangeListener((v, on) -> {
            prefs.edit().putBoolean(PREF_SKIP_MENU, on).apply();
            publishMenuShortcut(on);
        });
        row(p, R.string.hdr_direct, text(getString(R.string.direct_help), 12.5f, DIM), v -> direct.toggle(), direct);

        row(p, R.string.hdr_more, text(getString(R.string.more_help), 12.5f, DIM), v -> show(PAGE_MORE), arrow());
    }

    /** All ten at once, two in a row. */
    private void languagePage(LinearLayout p) {
        back(p, R.string.hdr_language);
        LinearLayout pair = null;
        for (int i = 0; i < languages.length; i++) {
            if (i % 2 == 0) {
                p.addView(pair = new LinearLayout(this));
                pair.setPadding(0, dp(i == 0 ? 8 : 0), 0, 0);
            }
            final String code = GameSettings.CODES[i];
            TextView t = languages[i] = text(GameSettings.NAMES[i], 16, 0);
            t.setTextColor(new ColorStateList(new int[][] { { android.R.attr.state_selected }, {} }, new int[] { BACK, LoadingView.CREAM }));
            t.setGravity(Gravity.CENTER_VERTICAL);
            t.setPadding(dp(14), 0, dp(14), 0);
            StateListDrawable bg = new StateListDrawable();
            bg.addState(new int[] { android.R.attr.state_selected, android.R.attr.state_focused }, shape(LoadingView.CREAM, FOCUS, 7));
            bg.addState(new int[] { android.R.attr.state_selected }, shape(LoadingView.CREAM, 0, 7));
            bg.addState(new int[] { android.R.attr.state_pressed }, shape(LINE, 0, 7));
            bg.addState(new int[] { android.R.attr.state_focused }, shape(PANEL, FOCUS, 7));
            t.setBackground(bg);
            t.setFocusable(true);
            t.setOnClickListener(v -> { setGameSetting(GameSettings.LANGUAGE, code); show(PAGE_MAIN); });
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(0, dp(46), 1);
            lp.setMargins(dp(2), dp(2), dp(2), dp(2));
            pair.addView(t, lp);
        }
    }

    private void modsPage(LinearLayout p) {
        back(p, R.string.hdr_mods);
        modList = column();
        p.addView(modList);
        addModBtn = button(R.string.btn_add_mod, v -> new AlertDialog.Builder(this)
                .setTitle(R.string.btn_add_mod)
                .setItems(new String[] { getString(R.string.mod_from_zip), getString(R.string.mod_from_folder) }, (d, which) -> pickMod(which == 0))
                .setNegativeButton(R.string.btn_cancel, null)
                .show());
        buttons(p, addModBtn);
    }

    private void morePage(LinearLayout p, SharedPreferences prefs) {
        back(p, R.string.hdr_more);

        iconSwitch = toggle(GameIcon.on(this));
        row(p, R.string.hdr_icon, text(getString(R.string.icon_help), 12.5f, DIM), v -> switchIcon(), iconSwitch);
        // the player took it off the home screen
        iconAgain = button(R.string.btn_icon_again, v -> {
            int bad = GameIcon.ask(this, new File(gameDir(this), "Mewgenics.exe"));
            if (bad != 0) status.setText(bad);
            ui.postDelayed(this::refreshIcon, 1500);        // some home screens add it without a question
        });
        LinearLayout.LayoutParams ip = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        ip.bottomMargin = dp(6);
        p.addView(iconAgain, ip);

        // 4 steps: 960 px for Adreno 610 / Mali-G57 up to the screen's own resolution
        p.addView(sectionHeader(getString(R.string.hdr_render_res)));
        RadioGroup resGroup = new RadioGroup(this);
        final int[] resModes = { 3, 0, 1, 2 };
        int[] resLabels = { R.string.res_low, R.string.res_perf, R.string.res_std, R.string.res_full };
        int curMode = getRenderMode(prefs), checkedId = 1000 + 2;
        for (int i = 0; i < resLabels.length; i++) {
            RadioButton rb = new RadioButton(this);
            rb.setId(1000 + i);
            rb.setText(resLabels[i]);
            rb.setTextColor(TEXT);
            rb.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14);
            rb.setButtonTintList(ColorStateList.valueOf(LoadingView.CREAM));
            resGroup.addView(rb);
            if (resModes[i] == curMode) checkedId = 1000 + i;
        }
        resGroup.check(checkedId);
        resGroup.setOnCheckedChangeListener((g, id) -> {
            int mode = resModes[Math.max(0, Math.min(resModes.length - 1, id - 1000))];
            prefs.edit().putInt(PREF_RENDER_MODE, mode).putBoolean(PREF_FULL_RES, mode == 2).apply();
        });
        p.addView(resGroup);

        Switch pill = toggle(prefs.getBoolean(PREF_TOUCH_PILL, true));
        pill.setOnCheckedChangeListener((v, on) -> prefs.edit().putBoolean(PREF_TOUCH_PILL, on).apply());
        row(p, R.string.hdr_touch, text(getString(R.string.touch_pill_label), 12.5f, DIM), v -> pill.toggle(), pill);
        p.addView(text(getString(R.string.touch_help), 12.5f, DIM));

        p.addView(sectionHeader(getString(R.string.hdr_game_files)));
        fileStatus = text("", 12.5f, DIM);
        p.addView(fileStatus);
        importBtn = button(R.string.btn_import_data, v -> pickFolder());
        if (BuildConfig.LAZY_JIT) buttons(p, importBtn, clearJitBtn = button(R.string.btn_clear_jit, v -> clearJitCache()));
        else buttons(p, importBtn);

        p.addView(sectionHeader(getString(R.string.hdr_diagnostics)));
        buttons(p, button(R.string.btn_copy_log, v -> copyDiagnosticLog()), button(R.string.btn_export_log, v -> exportDiagnosticLog()));

        TextView help = text(getString(R.string.help_footer,
                importDir(this).getAbsolutePath(),
                obbDir(this) != null ? obbDir(this).getAbsolutePath() : "Android/obb/" + getPackageName()), 12.5f, DIM);
        help.setPadding(0, dp(16), 0, dp(8));
        p.addView(help);
    }

    // ---- the game's own icon, see GameIcon

    private void refreshIcon() {
        iconAgain.setVisibility(GameIcon.on(this) && !GameIcon.isPinned(this) ? View.VISIBLE : View.GONE);
    }

    private void switchIcon() {
        ui.removeCallbacks(iconTick);
        if (GameIcon.on(this)) {
            GameIcon.off(this);
            restartMenu();
            return;
        }
        if (GameIcon.asking(this)) return;
        File exe = new File(gameDir(this), "Mewgenics.exe");
        int bad = exe.isFile() ? GameIcon.ask(this, exe) : R.string.icon_no_game;
        if (bad != 0) { status.setText(bad); return; }
        iconSwitch.setChecked(true);
        askedAway = false;
        iconSince = android.os.SystemClock.uptimeMillis();
        ui.postDelayed(iconTick, 400);
    }

    private long iconSince;

    /** Most home screens put a question over the menu, some just add the icon. None says when the player answers "no". */
    private final Runnable iconTick = new Runnable() {
        @Override public void run() {
            if (!GameIcon.asking(Launcher.this)) return;
            if (GameIcon.isPinned(Launcher.this)) {
                GameIcon.finish(Launcher.this);
                restartMenu();
            } else if (android.os.SystemClock.uptimeMillis() - iconSince < (askedAway ? 1500 : 6000)) {
                ui.postDelayed(this, 300);
            } else {
                GameIcon.cancel(Launcher.this);
                iconSwitch.setChecked(false);
            }
        }
    };

    /** About 10 seconds after an icon is gone, Android closes the task that was opened from it, with the game if it runs there.
     *  So the menu goes on in a new task that belongs to no icon. */
    private void restartMenu() {
        startActivity(new Intent(ACTION_MENU).setClass(this, Menu.class).putExtra("page", PAGE_MORE)
                .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_MULTIPLE_TASK));
        finishAndRemoveTask();
    }

    private void show(int which) {
        shown = which;
        for (int i = 0; i < page.length; i++) page[i].setVisibility(i == which ? View.VISIBLE : View.GONE);
        right.scrollTo(0, 0);
    }

    @SuppressWarnings("deprecation")
    @Override public void onBackPressed() {
        if (right != null && shown != PAGE_MAIN) show(PAGE_MAIN); else super.onBackPressed();
    }

    /** With "Open the game directly" on, a long press on the app's icon still leads to the menu. */
    private void publishMenuShortcut(boolean on) {
        try {
            ShortcutManager sm = getSystemService(ShortcutManager.class);
            if (sm == null) return;
            if (!on) { sm.removeAllDynamicShortcuts(); return; }
            Intent i = new Intent(ACTION_MENU).setClass(this, Menu.class);
            sm.setDynamicShortcuts(java.util.Collections.singletonList(new ShortcutInfo.Builder(this, "menu")
                    .setShortLabel(getString(R.string.shortcut_menu)).setActivity(GameIcon.current(this))
                    .setIcon(Icon.createWithResource(this, GameIcon.on(this) ? R.mipmap.ic_black : R.mipmap.ic_launcher)).setIntent(i).build()));
        } catch (RuntimeException ignored) { }      // the home screen may refuse; the switch itself still works
    }

    // ---- the pieces

    private LinearLayout column() {
        LinearLayout l = new LinearLayout(this);
        l.setOrientation(LinearLayout.VERTICAL);
        return l;
    }

    private TextView text(String s, float sp, int color) {
        TextView t = new TextView(this);
        t.setText(s);
        t.setTextSize(TypedValue.COMPLEX_UNIT_SP, sp);
        t.setTextColor(color);
        return t;
    }

    private GradientDrawable shape(int fill, int stroke, int radius) {
        GradientDrawable g = new GradientDrawable();
        g.setColor(fill);
        g.setCornerRadius(dp(radius));
        if (stroke != 0) g.setStroke(dp(stroke == FOCUS ? 2 : 1), stroke);
        return g;
    }

    private static StateListDrawable states(Drawable normal, Drawable pressed, Drawable focused) {
        StateListDrawable s = new StateListDrawable();
        s.addState(new int[] { android.R.attr.state_pressed }, pressed);
        s.addState(new int[] { android.R.attr.state_focused }, focused);
        s.addState(new int[0], normal);
        return s;
    }

    /** An outlined button; filled while it is "selected" (the frame rates). */
    private Button button(int label, View.OnClickListener l) {
        Button b = new Button(this);
        b.setText(label);
        b.setAllCaps(false);
        b.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14);
        b.setTypeface(Typeface.DEFAULT_BOLD);
        b.setMinWidth(dp(48)); b.setMinimumWidth(dp(48));
        b.setMinHeight(dp(40)); b.setMinimumHeight(dp(40));
        b.setPadding(dp(14), dp(6), dp(14), dp(6));
        b.setStateListAnimator(null);
        StateListDrawable bg = new StateListDrawable();
        bg.addState(new int[] { android.R.attr.state_selected, android.R.attr.state_focused }, shape(LoadingView.CREAM, FOCUS, 7));
        bg.addState(new int[] { android.R.attr.state_selected }, shape(LoadingView.CREAM, 0, 7));
        bg.addState(new int[] { android.R.attr.state_pressed }, shape(LINE, EDGE, 7));
        bg.addState(new int[] { android.R.attr.state_focused }, shape(PANEL, FOCUS, 7));
        bg.addState(new int[0], shape(PANEL, EDGE, 7));
        b.setBackground(bg);
        b.setTextColor(new ColorStateList(new int[][] { { android.R.attr.state_selected }, {} }, new int[] { BACK, LoadingView.CREAM }));
        b.setOnClickListener(l);
        return b;
    }

    private static void enable(View v, boolean on) {
        if (v == null) return;
        v.setEnabled(on);
        v.setAlpha(on ? 1 : 0.4f);
    }

    /** The row around it takes the touches; with a gamepad or keyboard the row has the focus. */
    private Switch toggle(boolean on) {
        Switch s = new Switch(this);
        s.setChecked(on);
        s.setClickable(false);
        s.setFocusable(false);
        int[][] st = { { android.R.attr.state_checked }, {} };
        s.setThumbTintList(new ColorStateList(st, new int[] { LoadingView.CREAM, DIM }));
        s.setTrackTintList(new ColorStateList(st, new int[] { DIM, EDGE }));
        return s;
    }

    private TextView arrow() {
        TextView t = text("›", 24, DIM);
        t.setImportantForAccessibility(View.IMPORTANT_FOR_ACCESSIBILITY_NO);
        return t;
    }

    private void line(LinearLayout p) {
        View v = new View(this);
        v.setBackgroundColor(LINE);
        p.addView(v, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, Math.max(1, dp(1))));
    }

    /** Name and a line of help on the left, the controls on the right. */
    private void row(LinearLayout p, int name, TextView help, View.OnClickListener l, View... controls) {
        if (p.getChildCount() > 0) line(p);
        LinearLayout r = new LinearLayout(this);
        r.setGravity(Gravity.CENTER_VERTICAL);
        r.setMinimumHeight(dp(54));
        r.setPadding(0, dp(7), 0, dp(7));
        LinearLayout words = column();
        TextView n = text(getString(name), 16, LoadingView.CREAM);
        n.setTypeface(Typeface.DEFAULT_BOLD);
        words.addView(n);
        if (help != null) words.addView(help);
        r.addView(words, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));
        for (View c : controls) {
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            lp.leftMargin = dp(8);
            r.addView(c, lp);
        }
        if (l != null) {
            r.setBackground(states(new ColorDrawable(0), new ColorDrawable(LINE), shape(PANEL, FOCUS, 7)));
            r.setFocusable(true);
            r.setOnClickListener(l);
        }
        p.addView(r);
    }

    private void back(LinearLayout p, int name) {
        TextView t = text("‹  " + getString(name), 18, LoadingView.CREAM);
        t.setTypeface(Typeface.DEFAULT_BOLD);
        t.setGravity(Gravity.CENTER_VERTICAL);
        t.setMinHeight(dp(52));
        t.setContentDescription(getString(R.string.back_from, getString(name)));
        t.setBackground(states(new ColorDrawable(0), new ColorDrawable(LINE), shape(PANEL, FOCUS, 7)));
        t.setFocusable(true);
        t.setOnClickListener(v -> show(PAGE_MAIN));
        p.addView(t, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        line(p);
    }

    private void buttons(LinearLayout p, Button... all) {
        LinearLayout r = new LinearLayout(this);
        r.setPadding(0, dp(8), 0, dp(4));
        for (Button b : all) {
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            lp.rightMargin = dp(8);
            r.addView(b, lp);
        }
        p.addView(r);
    }

    private void setGameSetting(String key, String value) {
        if (!GameSettings.put(userDir(this), key, value)) android.widget.Toast.makeText(this, R.string.settings_failed, android.widget.Toast.LENGTH_LONG).show();
        refreshGameSettings();
    }

    /** Read again after every return: the game writes the file too. A limit the menu does not offer leaves no choice ticked. */
    private void refreshGameSettings() {
        int i = java.util.Arrays.asList(CAPS).indexOf(GameSettings.frameCap(userDir(this)));
        for (int k = 0; k < fps.length; k++) fps[k].setSelected(k == i);
        int l = java.util.Arrays.asList(GameSettings.CODES).indexOf(GameSettings.language(userDir(this)));
        for (int k = 0; k < languages.length; k++) languages[k].setSelected(k == l);
        language.setText(GameSettings.name(GameSettings.language(userDir(this))));
    }

    private void refreshMods() {
        modList.removeAllViews();
        Mods mods = new Mods(this, gameDir(this));
        java.util.List<Mods.Mod> all = mods.list();
        int active = 0;
        for (Mods.Mod m : all) if (m.on) active++;
        modStatus.setText(all.isEmpty() ? getString(R.string.mods_empty) : getString(R.string.mods_count, active, all.size()));
        TextView note = text(getString(all.isEmpty() ? R.string.mods_none : R.string.mods_note), 13, DIM);
        note.setPadding(0, dp(8), 0, dp(4));
        modList.addView(note);
        for (Mods.Mod m : all) {
            LinearLayout row = new LinearLayout(this);
            row.setGravity(Gravity.CENTER_VERTICAL);
            CheckBox on = new CheckBox(this);
            on.setText(m.dll ? getString(R.string.mod_has_dll, m.title) : m.title);
            on.setTextColor(TEXT);
            on.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14);
            on.setButtonTintList(ColorStateList.valueOf(LoadingView.CREAM));
            on.setChecked(m.on);
            on.setOnCheckedChangeListener((v, checked) -> {
                if (!mods.setOn(m, checked)) status.setText(getString(R.string.mod_failed, m.dir.getName()));
                modList.post(this::refreshMods);
            });
            row.addView(on, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));
            Button del = button(R.string.btn_delete, v -> new AlertDialog.Builder(this)
                    .setMessage(getString(R.string.mod_delete_ask, m.title))
                    .setPositiveButton(R.string.btn_delete, (d, w) -> { Mods.delete(m.dir); refreshMods(); })
                    .setNegativeButton(R.string.btn_cancel, null)
                    .show());
            row.setPadding(0, dp(3), 0, dp(3));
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
        enable(addModBtn, false);
        enable(play, false);              // the game reads the folder when it starts
        status.setText(R.string.mod_adding);
        addingMod = true;
        new Thread(() -> {
            Mods mods = new Mods(this, gameDir(this));
            Mods.Result r = zip ? mods.addZip(uri) : mods.addFolder(uri);
            ui.post(() -> {
                addingMod = false;
                enable(addModBtn, true);
                refresh();
                status.setText(r.message);
            });
        }, "mod-import").start();
    }

    private TextView sectionHeader(String text) {
        TextView tv = new TextView(this);
        tv.setText(text);
        tv.setTextColor(LoadingView.CREAM);
        tv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 15);
        tv.setTypeface(Typeface.DEFAULT_BOLD);
        tv.setPadding(0, dp(16), 0, dp(4));
        return tv;
    }

    @Override protected void onResume() {
        super.onResume();
        if (play != null && importer == null && !addingMod) refresh();
        if (play != null && (preparing || Prepare.running())) watchPrepare();
        if (play != null) refreshIcon();
        if (play != null && GameIcon.asking(this)) {
            askedAway = true;
            iconSince = android.os.SystemClock.uptimeMillis();
            ui.removeCallbacks(iconTick);
            ui.post(iconTick);
        }
    }

    @Override protected void onPause() {
        super.onPause();
        ui.removeCallbacks(prepareTick);
        ui.removeCallbacks(iconTick);
    }

    /** First start (or a new game file / code format): translate the game, then start it. */
    private void watchPrepare() {
        preparing = true;
        enable(play, false);
        enable(importBtn, false);
        enable(clearJitBtn, false);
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
            enable(importBtn, true);
            refresh();
            launchGame(false);      // also after a failure: the game then translates as it goes, only slower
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
        enable(play, true);
        play.setText(ok ? R.string.btn_play : R.string.btn_import_data);
        long cacheBytes = BuildConfig.LAZY_JIT ? jitCacheBytes() : 0;
        enable(clearJitBtn, cacheBytes > 0);
        if (ok) {
            File g = new File(gameDir(this), "resources.gpak");
            String src = getString(gameDir(this).equals(importDir(this)) ? R.string.source_imported : R.string.source_plum_hub);
            String files = getString(R.string.status_data_found, g.length() / 1e9, src);
            if (cacheBytes > 0) files += "\n" + getString(R.string.status_jit_cache_ready, cacheBytes / 1e6);
            fileStatus.setText(files);
            String msg = getString(BuildConfig.LAZY_JIT && Prepare.needed(this) ? R.string.status_jit_first_run : R.string.status_ready);
            if (gameLaunched) {
                gameLaunched = false;
                String note = readCrashHint(new File(userDir(this), "runtime.log"));
                if (note != null) msg = msg + "\n⚠ " + note;
            }
            status.setText(msg);
        } else {
            status.setText(R.string.status_no_data);
            fileStatus.setText(R.string.status_no_data);
        }
        saveStatus.setText(SaveManager.allSlotsSummary(this, userDir(this)));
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

    /** The last start ended with an error of ours (not: closed by hand or by Android, which leaves no such line). */
    private boolean lastStartFailed() {
        String note = readCrashHint(new File(userDir(this), "runtime.log"));
        return note != null && !note.equals(getString(R.string.crash_hint_unexpected));
    }

    private void startGame() {
        if (Prepare.needed(this)) {
            Prepare.start(this);
            watchPrepare();
        } else launchGame(false);
    }

    private void launchGame(boolean direct) {
        SharedPreferences prefs = getSharedPreferences(PREFS, MODE_PRIVATE);
        GameSettings.prepare(userDir(this));
        Intent i = new Intent(this, MewActivity.class);
        i.putExtra(PREF_RENDER_MODE, getRenderMode(prefs));
        i.putExtra(PREF_TOUCH_PILL, prefs.getBoolean(PREF_TOUCH_PILL, true));
        i.putExtra(EXTRA_DIRECT, direct);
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
        enable(play, false);
        enable(importBtn, false);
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
                enable(importBtn, true);
                refresh();
                if (!r.ok || !GameImporter.installed(gameDir(this))) status.setText(r.message);
                else status.setText(r.message + getString(R.string.status_ready_suffix));
            });
        }, "import").start();
    }
}
