package ch.plum.mewgenics;

import android.content.SharedPreferences;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.util.DisplayMetrics;
import android.util.Log;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;
import android.widget.LinearLayout;
import android.widget.RelativeLayout;
import android.widget.TextView;

import org.libsdl.app.SDLActivity;

/** Runs the recompiled game: SDL3 hosts the window, input and audio; libmain.so is the game. */
public class MewActivity extends SDLActivity {
    /** Longest side of the render surface for Ultra-Perf / Performance / Standard presets. */
    static final int RENDER_LOW = 960;
    static final int RENDER_PERF = 1280;
    static final int RENDER_MAX = 1920;

    static native void nativeSetMouseMode(int mode);
    static native int nativeGetMouseMode();
    static native void nativeSetMiddleHold(boolean on);
    static native boolean nativeGetMiddleHold();
    private static native boolean nativeGameVisible();

    private final Handler ui = new Handler(Looper.getMainLooper());
    private TextView btnRight, btnMid, btnFold;
    private LinearLayout pill;
    private boolean folded;
    private final Runnable syncTask = new Runnable() {
        @Override public void run() {
            syncPillState();
            ui.postDelayed(this, 180);
        }
    };

    @Override protected String[] getLibraries() {
        return new String[] { "SDL3", "main" };
    }

    @Override protected String[] getArguments() {
        return new String[] { Launcher.gameDir(this).getAbsolutePath(), Launcher.userDir(this).getAbsolutePath() };
    }

    private int dp(int v) {
        return (int) TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_DIP, v, getResources().getDisplayMetrics());
    }

    @Override protected void onCreate(Bundle b) {
        // the time one frame may take, for the performance hint (gl_bridge.c)
        try { android.system.Os.setenv("W64_FRAME_CAP", GameSettings.frameCap(Launcher.userDir(this)), true); }
        catch (android.system.ErrnoException e) { android.util.Log.w("Mewgenics", "W64_FRAME_CAP: " + e); }
        super.onCreate(b);
        SharedPreferences prefs = getSharedPreferences(Launcher.PREFS, MODE_PRIVATE);
        int renderMode = getIntent() != null && getIntent().hasExtra(Launcher.PREF_RENDER_MODE)
                ? getIntent().getIntExtra(Launcher.PREF_RENDER_MODE, 1)
                : Launcher.getRenderMode(prefs);
        boolean showPill = getIntent() != null && getIntent().hasExtra(Launcher.PREF_TOUCH_PILL)
                ? getIntent().getBooleanExtra(Launcher.PREF_TOUCH_PILL, true)
                : prefs.getBoolean(Launcher.PREF_TOUCH_PILL, true);
        keepBarsHidden();
        applyRenderScale(renderMode);
        if (showPill) {
            installMousePill(prefs);
        }
        if (mLayout != null && !gameVisible()) mLayout.addView(new LoadingView(this,
                getIntent() != null && getIntent().getBooleanExtra(Launcher.EXTRA_DIRECT, false) ? this::backToMenu : null), new RelativeLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
    }

    /** From the loading screen, when the icon skipped the menu. The game has nothing to save yet, so its process just ends. */
    private void backToMenu() {
        startActivity(new android.content.Intent(Launcher.ACTION_MENU).setClass(this, Menu.class));
        finish();
        ui.postDelayed(() -> android.os.Process.killProcess(android.os.Process.myPid()), 400);
    }

    /** False while the game still loads. */
    static boolean gameVisible() { try { return nativeGameVisible(); } catch (Throwable t) { return false; } }

    /**
     * SDL hides the system bars with the old view flags, and Android 13 drops those when the previous window (the start
     * menu, a full-screen frontend) had the bars hidden already: the game then ran with both bars over it. Whenever the
     * bars come back they are hidden again; a swipe from the edge still shows them for a moment.
     */
    private void keepBarsHidden() {
        if (android.os.Build.VERSION.SDK_INT < 30) return;
        int bars = android.view.WindowInsets.Type.systemBars();
        android.view.View decor = getWindow().getDecorView();
        Runnable hide = () -> {
            android.view.WindowInsetsController c = getWindow().getInsetsController();
            if (c == null) return;
            c.setSystemBarsBehavior(android.view.WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
            c.hide(bars);
        };
        decor.setOnApplyWindowInsetsListener((v, in) -> {
            if (in.isVisible(android.view.WindowInsets.Type.statusBars()) || in.isVisible(android.view.WindowInsets.Type.navigationBars())) v.post(hide);
            return v.onApplyWindowInsets(in);
        });
    }

    @Override protected void onResume() {
        super.onResume();
        if (pill != null) { ui.removeCallbacks(syncTask); ui.postDelayed(syncTask, 200); }
    }

    @Override protected void onPause() {
        super.onPause();
        ui.removeCallbacks(syncTask);
    }

    private void applyRenderScale(int mode) {
        if (mSurface == null) return;
        if (mode == 2) return; // Native full resolution
        int cap = (mode == 3) ? RENDER_LOW : ((mode == 0) ? RENDER_PERF : RENDER_MAX);
        DisplayMetrics dm = new DisplayMetrics();
        getWindowManager().getDefaultDisplay().getRealMetrics(dm);
        int w = Math.max(dm.widthPixels, dm.heightPixels), h = Math.min(dm.widthPixels, dm.heightPixels);
        if (w <= cap) return;
        int sw = cap, sh = Math.round((float) h * cap / w);
        Log.i("Mewgenics", "render surface " + sw + "x" + sh + " (display " + w + "x" + h + ", mode " + mode + ")");
        mSurface.setLayoutParams(new RelativeLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        mSurface.getHolder().setFixedSize(sw, sh);
        nativeSetenv("W64_RENDER_SIZE", sw + "x" + sh);
    }

    private void installMousePill(SharedPreferences prefs) {
        if (mLayout == null) return;
        pill = new LinearLayout(this);
        pill.setOrientation(LinearLayout.VERTICAL);
        pill.setGravity(Gravity.CENTER_HORIZONTAL);
        pill.setPadding(dp(4), dp(4), dp(4), dp(4));
        GradientDrawable bg = new GradientDrawable();
        bg.setColor(Color.argb(155, 22, 18, 30));
        bg.setCornerRadius(dp(14));
        bg.setStroke(dp(1), Color.argb(110, 255, 214, 120));
        pill.setBackground(bg);

        // Drag handle + collapse toggle
        btnFold = makeBtn("≡ ›", 12, dp(38), dp(24));
        btnFold.setTextColor(Color.argb(200, 210, 200, 220));
        pill.addView(btnFold);

        // R = Right-Click (tap = next tap is right click, long-press = locked right click)
        btnRight = makeBtn("R", 15, dp(38), dp(36));
        btnRight.setOnClickListener(v -> {
            int cur = safeGetMouseMode();
            int next = (cur == 0) ? 1 : 0;
            safeSetMouseMode(next);
            syncPillState();
        });
        btnRight.setOnLongClickListener(v -> {
            int cur = safeGetMouseMode();
            safeSetMouseMode(cur == 2 ? 0 : 2);
            syncPillState();
            return true;
        });
        pill.addView(btnRight);

        // M = Middle-Click (toggles tactical view hold ON / OFF)
        btnMid = makeBtn("M", 15, dp(38), dp(36));
        btnMid.setOnClickListener(v -> {
            boolean cur = safeGetMiddleHold();
            safeSetMiddleHold(!cur);
            syncPillState();
        });
        pill.addView(btnMid);

        // Draggable handle: tap folds/unfolds, drag repositions pill anywhere on screen
        btnFold.setOnTouchListener(new View.OnTouchListener() {
            float downRx, downRy, startX, startY;
            boolean dragging;
            @Override public boolean onTouch(View v, MotionEvent ev) {
                switch (ev.getActionMasked()) {
                case MotionEvent.ACTION_DOWN:
                    downRx = ev.getRawX(); downRy = ev.getRawY();
                    startX = pill.getX(); startY = pill.getY();
                    dragging = false;
                    return true;
                case MotionEvent.ACTION_MOVE:
                    float dx = ev.getRawX() - downRx, dy = ev.getRawY() - downRy;
                    if (!dragging && (dx * dx + dy * dy) > dp(8) * dp(8)) dragging = true;
                    if (dragging) {
                        int pw = mLayout.getWidth(), ph = mLayout.getHeight();
                        float nx = Math.max(dp(4), Math.min(pw - pill.getWidth() - dp(4), startX + dx));
                        float ny = Math.max(dp(4), Math.min(ph - pill.getHeight() - dp(4), startY + dy));
                        pill.setX(nx); pill.setY(ny);
                    }
                    return true;
                case MotionEvent.ACTION_UP:
                    if (dragging) {
                        prefs.edit().putFloat(Launcher.PREF_PILL_X, pill.getX()).putFloat(Launcher.PREF_PILL_Y, pill.getY()).apply();
                    } else {
                        folded = !folded;
                        btnRight.setVisibility(folded ? View.GONE : View.VISIBLE);
                        btnMid.setVisibility(folded ? View.GONE : View.VISIBLE);
                        btnFold.setText(folded ? "‹" : "≡ ›");
                    }
                    return true;
                }
                return false;
            }
        });

        RelativeLayout.LayoutParams lp = new RelativeLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        lp.addRule(RelativeLayout.ALIGN_PARENT_RIGHT);
        lp.addRule(RelativeLayout.CENTER_VERTICAL);
        lp.rightMargin = dp(8);
        mLayout.addView(pill, lp);

        // Restore saved drag position once laid out
        if (prefs.contains(Launcher.PREF_PILL_X) && prefs.contains(Launcher.PREF_PILL_Y)) {
            final float sx = prefs.getFloat(Launcher.PREF_PILL_X, -1f);
            final float sy = prefs.getFloat(Launcher.PREF_PILL_Y, -1f);
            pill.post(() -> {
                int pw = mLayout.getWidth(), ph = mLayout.getHeight();
                if (pw > 0 && ph > 0 && sx >= 0 && sy >= 0) {
                    pill.setX(Math.max(dp(4), Math.min(pw - pill.getWidth() - dp(4), sx)));
                    pill.setY(Math.max(dp(4), Math.min(ph - pill.getHeight() - dp(4), sy)));
                }
            });
        }
        syncPillState();
    }

    private TextView makeBtn(String label, float sp, int w, int h) {
        TextView tv = new TextView(this);
        tv.setText(label);
        tv.setTextSize(TypedValue.COMPLEX_UNIT_SP, sp);
        tv.setTypeface(Typeface.DEFAULT_BOLD);
        tv.setGravity(Gravity.CENTER);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(w, h);
        lp.topMargin = dp(3);
        tv.setLayoutParams(lp);
        return tv;
    }

    private void styleBtn(TextView tv, int bgColor, int fgColor) {
        GradientDrawable d = new GradientDrawable();
        d.setColor(bgColor);
        d.setCornerRadius(dp(10));
        tv.setBackground(d);
        tv.setTextColor(fgColor);
    }

    private void syncPillState() {
        if (btnRight == null || btnMid == null) return;
        int rm = safeGetMouseMode();
        if (rm == 2) {
            btnRight.setText("R🔒");
            styleBtn(btnRight, Color.argb(230, 230, 110, 20), Color.WHITE);
        } else if (rm == 1) {
            btnRight.setText("R");
            styleBtn(btnRight, Color.argb(225, 245, 180, 40), Color.rgb(24, 18, 30));
        } else {
            btnRight.setText("R");
            styleBtn(btnRight, Color.argb(120, 65, 58, 82), Color.rgb(235, 230, 245));
        }

        boolean mh = safeGetMiddleHold();
        if (mh) {
            styleBtn(btnMid, Color.argb(225, 65, 195, 235), Color.rgb(16, 22, 32));
        } else {
            styleBtn(btnMid, Color.argb(120, 65, 58, 82), Color.rgb(235, 230, 245));
        }
    }

    private int safeGetMouseMode()     { try { return nativeGetMouseMode(); } catch (Throwable t) { return 0; } }
    private void safeSetMouseMode(int m) { try { nativeSetMouseMode(m); } catch (Throwable t) {} }
    private boolean safeGetMiddleHold() { try { return nativeGetMiddleHold(); } catch (Throwable t) { return false; } }
    private void safeSetMiddleHold(boolean on) { try { nativeSetMiddleHold(on); } catch (Throwable t) {} }
}
