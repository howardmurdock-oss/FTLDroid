package com.ftldroid.launcher;

import android.content.Context;
import android.content.Intent;
import android.content.pm.ShortcutInfo;
import android.content.pm.ShortcutManager;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.Rect;
import android.graphics.drawable.Icon;
import android.util.Log;

import java.io.File;
import java.util.List;

/**
 * The "FTL" shortcut, which opens the game directly (through PlayActivity). Its icon is
 * the game's own, read at runtime from the installed files (exe_icon.bmp), so the APK
 * carries no game artwork. Android doesn't let an app change its app-list icon at
 * runtime, so the shortcut is offered for the home screen, and also shown when the
 * app icon is long-pressed.
 */
final class HomeShortcut {
    private static final String ID = "play";

    private HomeShortcut() {}

    /** True once the installed game files include the icon. */
    static boolean available(GameInstaller installer) {
        return installer.file(GameInstaller.ICON).isFile();
    }

    static boolean pinned(Context ctx) {
        ShortcutManager sm = ctx.getSystemService(ShortcutManager.class);
        for (ShortcutInfo s : sm.getPinnedShortcuts()) if (ID.equals(s.getId())) return true;
        return false;
    }

    /** Keeps the long-press shortcut (and a pinned one's icon) up to date. */
    static void publish(Context ctx, GameInstaller installer) {
        ShortcutInfo info = build(ctx, installer);
        if (info == null) return;
        ShortcutManager sm = ctx.getSystemService(ShortcutManager.class);
        try {
            sm.setDynamicShortcuts(List.of(info));
            sm.updateShortcuts(List.of(info));
        } catch (RuntimeException e) {
            Log.w("FTLDroid", "shortcut update failed", e);
        }
    }

    /** Asks the home screen to add the shortcut; Android shows its own confirmation. */
    static boolean requestPin(Context ctx, GameInstaller installer) {
        ShortcutManager sm = ctx.getSystemService(ShortcutManager.class);
        ShortcutInfo info = build(ctx, installer);
        if (info == null || !sm.isRequestPinShortcutSupported()) return false;
        return sm.requestPinShortcut(info, null);
    }

    private static ShortcutInfo build(Context ctx, GameInstaller installer) {
        Icon icon = icon(installer.file(GameInstaller.ICON));
        if (icon == null) return null;
        Intent play = new Intent(Intent.ACTION_MAIN).setClass(ctx, PlayActivity.class);
        return new ShortcutInfo.Builder(ctx, ID)
                .setShortLabel("FTL")
                .setLongLabel("FTL: Faster Than Light")
                .setIcon(icon)
                .setIntent(play)
                .build();
    }

    /**
     * An adaptive icon from the game's 64x64 bitmap. Adaptive icons are 108 units with
     * the middle 72 visible, and launchers round off the corners of that. The game's
     * "FTL" sits in the image's bottom-right corner, so the image covers only 60 units
     * on black, which keeps the letters clear of rounded-square masks.
     */
    private static Icon icon(File bmp) {
        Bitmap src = BitmapFactory.decodeFile(bmp.getAbsolutePath());
        if (src == null) return null;
        int size = 432, art = 240;   // 108 and 60 units at 4 px each
        Bitmap out = Bitmap.createBitmap(size, size, Bitmap.Config.ARGB_8888);
        Canvas c = new Canvas(out);
        c.drawColor(Color.BLACK);
        int o = (size - art) / 2;
        c.drawBitmap(src, null, new Rect(o, o, o + art, o + art), new Paint(Paint.FILTER_BITMAP_FLAG));
        src.recycle();
        return Icon.createWithAdaptiveBitmap(out);
    }
}
