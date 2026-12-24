package ch.plum.mewgenics;

import android.app.Activity;
import android.content.Context;
import android.content.SharedPreferences;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Matrix;
import android.graphics.Paint;
import android.graphics.Typeface;
import android.graphics.drawable.Drawable;
import android.graphics.drawable.GradientDrawable;
import android.os.SystemClock;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.Button;
import android.widget.FrameLayout;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.TextView;

/**
 * Covers the game until it shows a picture: without it the screen is dark or black for most of the time the game loads.
 * Title and colours are those of the start screen. The bar follows the time the last start took and waits near the end if
 * this one is slower; the game does not say how far it is. Touches go through to the game.
 */
final class LoadingView extends FrameLayout {
    /** A file of its own: the game runs in another process than the start screen, which writes Launcher.PREFS. */
    private static final String PREFS = "loading", PREF_LAST_START = "last_start_ms";
    private static final long FIRST_GUESS_MS = 18_000;
    /** Shared with the start screen. */
    static final int CREAM = Color.rgb(236, 228, 212), PAW = Color.rgb(102, 100, 108);
    private static final int TRACK = Color.rgb(44, 44, 44), GREY = Color.rgb(190, 180, 200);

    private final Bar bar;
    private final long t0 = SystemClock.elapsedRealtime(), expected;
    private boolean leaving;

    private final Runnable tick = new Runnable() {
        @Override public void run() {
            if (MewActivity.gameVisible()) { leave(); return; }
            float x = (float) (SystemClock.elapsedRealtime() - t0) / expected;
            // straight up to 90 %, then slower and slower: it never says "done" before the game does
            bar.set(x < 0.9f ? x : 0.9f + 0.09f * (1 - (float) Math.exp(-(x - 0.9f) * 5)));
            postDelayed(this, 33);
        }
    };

    /** @param toMenu for a button in the corner, or null: the player came from the menu */
    LoadingView(Activity a, Runnable toMenu) {
        super(a);
        // the last start may have been left in the background for an hour
        expected = Math.min(60_000, Math.max(2000, prefs().getLong(PREF_LAST_START, FIRST_GUESS_MS)));
        setBackgroundColor(Color.BLACK);
        LinearLayout col = new LinearLayout(a);
        col.setOrientation(LinearLayout.VERTICAL);
        col.setGravity(Gravity.CENTER);
        addView(col, new LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));

        LinearLayout.LayoutParams pp = new LinearLayout.LayoutParams(dp(120), dp(120));
        pp.bottomMargin = dp(8);
        col.addView(paw(a, dp(120), PAW), pp);

        TextView title = new TextView(a);
        title.setText("MEWGENICS");
        title.setTextColor(CREAM);
        title.setTextSize(TypedValue.COMPLEX_UNIT_SP, 44);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        col.addView(title, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        bar = new Bar(a);
        LinearLayout.LayoutParams bp = new LinearLayout.LayoutParams(dp(300), dp(4));
        bp.topMargin = dp(20);
        col.addView(bar, bp);

        TextView text = new TextView(a);
        text.setText(R.string.status_loading);
        text.setTextColor(GREY);
        text.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14);
        LinearLayout.LayoutParams tp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        tp.topMargin = dp(14);
        col.addView(text, tp);

        if (toMenu != null) {
            Button menu = new Button(a);
            menu.setText(R.string.shortcut_menu);
            menu.setAllCaps(false);
            menu.setTextColor(CREAM);
            menu.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14);
            menu.setStateListAnimator(null);
            GradientDrawable g = new GradientDrawable();
            g.setCornerRadius(dp(7));
            g.setStroke(dp(1), Color.rgb(87, 81, 94));
            menu.setBackground(g);
            menu.setOnClickListener(v -> { if (!leaving) { menu.setEnabled(false); toMenu.run(); } });
            LayoutParams mp = new LayoutParams(dp(92), dp(44), Gravity.TOP | Gravity.END);
            mp.setMargins(0, dp(24), dp(32), 0);
            addView(menu, mp);
        }
    }

    /** The game's paw (GameIcon), before the import the one of the app's icon without the empty border an icon needs: 66 of the drawing's 108 units, from (21, 22). */
    static ImageView paw(Context c, int px, int color) {
        ImageView v = new ImageView(c);
        v.setImportantForAccessibility(IMPORTANT_FOR_ACCESSIBILITY_NO);
        Bitmap own = GameIcon.paw(c);
        if (own != null) { v.setImageBitmap(own); return v; }
        Drawable d = c.getDrawable(R.drawable.ic_paw).mutate();
        d.setTint(color);
        v.setImageDrawable(d);
        float unit = d.getIntrinsicWidth() / 108f, scale = px / (66 * unit);
        Matrix m = new Matrix();
        m.setScale(scale, scale);
        m.postTranslate(-21 * unit * scale, -22 * unit * scale);
        v.setScaleType(ImageView.ScaleType.MATRIX);
        v.setImageMatrix(m);
        return v;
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
            paint.setColor(CREAM);
            c.drawRoundRect(0, 0, Math.max(h, w * part), h, r, r, paint);
        }
    }
}
