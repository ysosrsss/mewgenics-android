package ch.plum.mewgenics;

import android.app.Activity;
import android.content.Intent;
import android.os.Bundle;

/**
 * The entries under the held icon (res/xml/shortcuts.xml). The home screen always starts those in an emptied task, which would
 * close a running game. So they start this one, in a task of its own, and it goes on to the menu or the game in theirs.
 */
public final class Open extends Activity {
    @Override protected void onCreate(Bundle b) {
        super.onCreate(b);
        // the identifier makes each request a new one: Android would only bring back what is there for a repeated one
        startActivity(new Intent(getIntent().getAction()).setClass(this, Menu.class).setIdentifier(String.valueOf(System.nanoTime()))
                .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
        finish();
    }
}
