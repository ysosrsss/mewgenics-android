package ch.plum.mewgenics;

import android.app.Activity;
import android.content.Context;
import android.content.SharedPreferences;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.Typeface;
import android.os.SystemClock;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.LinearLayout;
import android.widget.TextView;

/**
 * Covers the game until it runs: without it the screen is black while the game loads. Title and colours are those of the
 * start screen. The bar follows the time the last start took and waits near the end if this one is slower; the game does not
 * say how far it is. Touches go through to the game. (When to leave: from MewDroid Duo.)
 */
final class LoadingView extends LinearLayout {
    /** A file of its own: the game runs in another process than the start screen, which writes Launcher.PREFS. */
    private static final String PREFS = "loading", PREF_LAST_START = "last_start_ms";
    private static final long FIRST_GUESS_MS = 15_000;
    private static final int GOLD = Color.rgb(255, 214, 120), TRACK = Color.rgb(44, 44, 44), GREY = Color.rgb(190, 180, 200);

    private final Bar bar;
    private final long t0 = SystemClock.elapsedRealtime(), expected;
    private boolean leaving;
    private int ticks, last, smooth, waited;

    private final Runnable tick = new Runnable() {
        @Override public void run() {
            // its first frames after loading take long and are black: wait until it runs smoothly
            int f = ++ticks % 3 == 0 ? MewActivity.gameFrames() : 0;
            if (f > 0) {
                smooth = last > 0 && f - last >= 2 ? smooth + 1 : 0;
                if (smooth >= 3 || ++waited > 60) { leave(); return; }
                last = f;
            }
            float x = (float) (SystemClock.elapsedRealtime() - t0) / expected;
            // straight up to 90 %, then slower and slower: it never says "done" before the game does
            bar.set(x < 0.9f ? x : 0.9f + 0.09f * (1 - (float) Math.exp(-(x - 0.9f) * 5)));
            postDelayed(this, 33);
        }
    };

    LoadingView(Activity a) {
        super(a);
        expected = Math.max(2000, prefs().getLong(PREF_LAST_START, FIRST_GUESS_MS));
        setOrientation(VERTICAL);
        setGravity(Gravity.CENTER);
        setBackgroundColor(Color.BLACK);

        TextView title = new TextView(a);
        title.setText("MEWGENICS");
        title.setTextColor(GOLD);
        title.setTextSize(TypedValue.COMPLEX_UNIT_SP, 44);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        addView(title, new LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        bar = new Bar(a);
        LayoutParams bp = new LayoutParams(dp(300), dp(4));
        bp.topMargin = dp(20);
        addView(bar, bp);

        TextView text = new TextView(a);
        text.setText(R.string.status_loading);
        text.setTextColor(GREY);
        text.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14);
        LayoutParams tp = new LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        tp.topMargin = dp(14);
        addView(text, tp);
    }

    private SharedPreferences prefs() { return getContext().getSharedPreferences(PREFS, Context.MODE_PRIVATE); }

    private int dp(int v) { return (int) TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_DIP, v, getResources().getDisplayMetrics()); }

    @Override protected void onAttachedToWindow() { super.onAttachedToWindow(); post(tick); }

    @Override protected void onDetachedFromWindow() { removeCallbacks(tick); super.onDetachedFromWindow(); }

    private void leave() {
        if (leaving) return;
        leaving = true;
        bar.set(1);
        prefs().edit().putLong(PREF_LAST_START, SystemClock.elapsedRealtime() - t0).apply();
        animate().alpha(0).setDuration(250);
        postDelayed(() -> { if (getParent() != null) ((ViewGroup) getParent()).removeView(this); }, 300);
    }

    private static final class Bar extends View {
        private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private float part;

        Bar(Context c) { super(c); }

        void set(float p) { part = p; invalidate(); }

        @Override protected void onDraw(Canvas c) {
            float w = getWidth(), h = getHeight(), r = h / 2;
            paint.setColor(TRACK);
            c.drawRoundRect(0, 0, w, h, r, r, paint);
            paint.setColor(GOLD);
            c.drawRoundRect(0, 0, Math.max(h, w * part), h, r, r, paint);
        }
    }
}
