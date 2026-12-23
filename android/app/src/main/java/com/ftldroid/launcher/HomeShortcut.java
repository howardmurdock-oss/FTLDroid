package com.ftldroid.launcher;

import android.content.Context;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.content.pm.ResolveInfo;
import android.content.pm.ShortcutInfo;
import android.content.pm.ShortcutManager;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.LinearGradient;
import android.graphics.Paint;
import android.graphics.PorterDuff;
import android.graphics.PorterDuffXfermode;
import android.graphics.Rect;
import android.graphics.Shader;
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
        Icon icon = icon(ctx, installer.file(GameInstaller.ICON));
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
     * The shortcut's icon, from the game's 64x64 bitmap. The game's "FTL" sits in the
     * image's bottom-right corner, so the image never fills the icon: it sits on black,
     * clear of the launcher's rounded corners, and its left and top edges (the planet)
     * fade into the black so it doesn't read as a square inside the icon.
     *
     * Most launchers get an adaptive icon (108 units, the middle 72 visible; the image
     * covers 63). Lenovo's ZUI launcher shrinks adaptive shortcut icons onto a plate
     * coloured from the icon's quarters (the letters' quarter comes out white), but
     * fills its shape with a plain bitmap, so it gets one, with the image moved up and
     * left to clear the app badge it draws on the bottom-right corner.
     */
    private static Icon icon(Context ctx, File bmp) {
        Bitmap src = BitmapFactory.decodeFile(bmp.getAbsolutePath());
        if (src == null) return null;
        boolean zui = "com.zui.launcher".equals(homePackage(ctx));
        int size = zui ? 256 : 432;
        int art = zui ? 200 : 252;
        int x = zui ? 14 : (size - art) / 2, y = x;

        Bitmap img = Bitmap.createBitmap(art, art, Bitmap.Config.ARGB_8888);
        Canvas ic = new Canvas(img);
        ic.drawBitmap(src, null, new Rect(0, 0, art, art), new Paint(Paint.FILTER_BITMAP_FLAG));
        src.recycle();
        int fade = art * 18 / 100;
        Paint mask = new Paint();
        mask.setXfermode(new PorterDuffXfermode(PorterDuff.Mode.DST_IN));
        mask.setShader(new LinearGradient(0, 0, fade, 0, Color.TRANSPARENT, Color.BLACK,
                Shader.TileMode.CLAMP));
        ic.drawRect(0, 0, art, art, mask);
        mask.setShader(new LinearGradient(0, 0, 0, fade, Color.TRANSPARENT, Color.BLACK,
                Shader.TileMode.CLAMP));
        ic.drawRect(0, 0, art, art, mask);

        Bitmap out = Bitmap.createBitmap(size, size, Bitmap.Config.ARGB_8888);
        Canvas c = new Canvas(out);
        c.drawColor(Color.BLACK);
        c.drawBitmap(img, x, y, null);
        img.recycle();
        return zui ? Icon.createWithBitmap(out) : Icon.createWithAdaptiveBitmap(out);
    }

    /** The default home screen's package, or null. */
    private static String homePackage(Context ctx) {
        Intent home = new Intent(Intent.ACTION_MAIN).addCategory(Intent.CATEGORY_HOME);
        ResolveInfo ri = ctx.getPackageManager().resolveActivity(home, PackageManager.MATCH_DEFAULT_ONLY);
        return ri != null && ri.activityInfo != null ? ri.activityInfo.packageName : null;
    }
}
