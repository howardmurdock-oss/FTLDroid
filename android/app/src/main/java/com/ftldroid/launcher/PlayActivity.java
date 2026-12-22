package com.ftldroid.launcher;

import android.app.Activity;
import android.content.Intent;
import android.os.Bundle;

/**
 * Opened by the "FTL" home-screen shortcut. Starts the game directly, skipping the
 * launcher screen, unless something needs the launcher first: the game isn't
 * installed, or the mod list has changes that haven't been applied (the launcher
 * then asks about them, as its Play button does).
 */
public class PlayActivity extends Activity {
    static final String EXTRA_PLAY = "com.ftldroid.launcher.PLAY";

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        GameInstaller installer = new GameInstaller(this);
        boolean ready = installer.isInstalled() && !new ModManager(this, installer).isDirty();
        if (ready) {
            startActivity(new Intent(this, GameActivity.class).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
        } else {
            startActivity(new Intent(this, SetupActivity.class)
                    .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
                    .putExtra(EXTRA_PLAY, installer.isInstalled()));
        }
        finish();
    }
}
