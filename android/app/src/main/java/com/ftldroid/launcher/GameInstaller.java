package com.ftldroid.launcher;

import android.content.ContentResolver;
import android.content.Context;
import android.content.res.AssetManager;
import android.net.Uri;

import androidx.documentfile.provider.DocumentFile;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.security.MessageDigest;
import java.util.ArrayList;
import java.util.List;
import java.util.Locale;
import java.util.Properties;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;

/**
 * Sets up the private game folder from the user's own FTL files.
 *
 * Layout of files/game/:
 *   FTL.amd64, ftl.dat, amd64/libsteam_api.so            (the game, Linux 64-bit)
 *   ftl.dat.vanilla                                       (Steam download's ftl.dat, if any)
 *   Hyperspace.1.6.1x.amd64.so, liblua5.3.so.0           (optional mod loader)
 *   x86_64/libstdc++.so.6, x86_64/libgcc_s.so.1          (bundled runtime, for Hyperspace)
 *   x86_64/libftldroid_saves.so                          (save slots, preloaded if turned on)
 *   exe_icon.bmp                                          (the game's icon, for the home-screen shortcut)
 *   install.properties                                    (detected build and options)
 */
final class GameInstaller {
    /** FTL 1.6.13, Linux amd64, as shipped on Steam. */
    static final String STEAM_1613_MD5 = "fed738d678d633075bd720e3a77452cd";
    static final long VANILLA_FTL_DAT_SIZE = 280573482L;

    static final String HS_1613 = "Hyperspace.1.6.13.amd64.so";
    static final String HS_1612 = "Hyperspace.1.6.12.amd64.so";
    /** The game's own 64x64 icon, from the Linux release's data/ folder. */
    static final String ICON = "exe_icon.bmp";
    static final String LUA = "liblua5.3.so.0";

    interface Progress {
        void update(String message);
    }

    final File gameDir;
    private final Context ctx;

    GameInstaller(Context ctx) {
        this.ctx = ctx.getApplicationContext();
        this.gameDir = new File(ctx.getFilesDir(), "game");
    }

    File file(String name) { return new File(gameDir, name); }

    boolean isInstalled() {
        return file("FTL.amd64").isFile() && file("ftl.dat").isFile();
    }

    Properties props() {
        Properties p = new Properties();
        File f = file("install.properties");
        if (f.isFile()) {
            try (InputStream in = new FileInputStream(f)) { p.load(in); } catch (IOException ignored) { }
        }
        return p;
    }

    /** Hyperspace library to preload, or null for vanilla. */
    String hyperspace() {
        Properties p = props();
        if ("false".equals(p.getProperty("hyperspace_enabled"))) return null;
        String hs = p.getProperty("hyperspace", "");
        return hs.isEmpty() || !file(hs).isFile() ? null : hs;
    }

    boolean hasHyperspaceLib() {
        return file(HS_1613).isFile() || file(HS_1612).isFile();
    }

    void setHyperspaceEnabled(boolean on) throws IOException {
        setProperty("hyperspace_enabled", on ? "true" : "false");
    }

    synchronized void setProperty(String key, String value) throws IOException {
        Properties p = props();
        p.setProperty(key, value);
        gameDir.mkdirs();
        try (OutputStream out = new FileOutputStream(file("install.properties"))) {
            p.store(out, "FTL launcher install state");
        }
    }

    /** Writes a file into the game folder from a stream (left open). */
    void writeGameFile(String name, InputStream in) throws IOException {
        copyNoClose(in, file(name));
        file(name).setExecutable(true, false);
    }

    /**
     * Makes sure ftl.dat.vanilla exists (the base mods are applied to) and that
     * ftl.dat is a real file. Returns false if no vanilla copy is available.
     */
    boolean ensureVanillaBackup() throws IOException {
        File dat = file("ftl.dat"), vanilla = file("ftl.dat.vanilla");
        boolean link = java.nio.file.Files.isSymbolicLink(dat.toPath());
        if (!vanilla.isFile()) {
            if (dat.isFile() && dat.length() == VANILLA_FTL_DAT_SIZE) {
                try (InputStream in = new FileInputStream(dat)) { copy(in, vanilla); }
            } else {
                return false;
            }
        }
        if (link) dat.delete();   // left over from early test builds; ftlman writes a real file
        return true;
    }

    String describe() {
        if (!isInstalled()) return "FTL is not installed yet.";
        Properties p = props();
        String build = p.getProperty("build", "unknown");
        String hs = hyperspace();
        long datSize = file("ftl.dat").length();
        boolean vanillaDat = datSize == VANILLA_FTL_DAT_SIZE
                || (file("ftl.dat.vanilla").isFile() && datSize == file("ftl.dat.vanilla").length());
        StringBuilder sb = new StringBuilder();
        sb.append("Installed: ").append(build.equals("steam-1.6.13") ? "FTL 1.6.13 (Steam, Linux)"
                : build.equals("unknown") ? "FTL (Linux, unrecognised build)" : build);
        sb.append("\nData: ").append(vanillaDat ? "vanilla ftl.dat" : "modded ftl.dat")
          .append(String.format(Locale.US, " (%.0f MB)", datSize / 1048576.0));
        sb.append("\nHyperspace: ").append(hs == null ? "not installed (vanilla)" : hs);
        if (hs == null && !vanillaDat)
            sb.append("\n\nThis ftl.dat looks modded but Hyperspace isn't installed;"
                    + " mods like Multiverse need it. Import the Hyperspace Linux files.");
        return sb.toString();
    }

    // ---------------------------------------------------------------- import

    /** What a file in the user's folder/zip is, by its path; null if not needed. */
    private static String targetFor(String path) {
        String p = path.replace('\\', '/');
        String name = p.substring(p.lastIndexOf('/') + 1);
        switch (name) {
            case "FTL.amd64":
            case "ftl.dat":
            case HS_1613:
            case HS_1612:
            case LUA:
            case ICON:
                return name;
            case "libsteam_api.so":
                return p.contains("amd64/") ? "amd64/libsteam_api.so" : null;
        }
        return null;
    }

    /** Imports from a folder picked with the system file picker. */
    List<String> importTree(Uri tree, Progress progress) throws IOException {
        DocumentFile root = DocumentFile.fromTreeUri(ctx, tree);
        if (root == null) throw new IOException("Can't open that folder.");
        List<String> imported = new ArrayList<>();
        walk(root, "", 0, imported, progress);
        finish(imported);
        return imported;
    }

    private void walk(DocumentFile dir, String path, int depth, List<String> out, Progress progress)
            throws IOException {
        if (depth > 6) return;
        for (DocumentFile f : dir.listFiles()) {
            String name = f.getName();
            if (name == null) continue;
            String p = path + name;
            if (f.isDirectory()) {
                walk(f, p + "/", depth + 1, out, progress);
            } else {
                String target = targetFor(p);
                if (target != null && !out.contains(target)) {
                    progress.update("Copying " + name + "…");
                    try (InputStream in = ctx.getContentResolver().openInputStream(f.getUri())) {
                        copy(in, file(target));
                    }
                    out.add(target);
                }
            }
        }
    }

    /** Imports from a zip picked with the system file picker. */
    List<String> importZip(Uri zip, Progress progress) throws IOException {
        List<String> imported = new ArrayList<>();
        ContentResolver cr = ctx.getContentResolver();
        try (InputStream raw = cr.openInputStream(zip); ZipInputStream z = new ZipInputStream(raw)) {
            ZipEntry e;
            while ((e = z.getNextEntry()) != null) {
                if (e.isDirectory()) continue;
                String target = targetFor(e.getName());
                if (target == null || imported.contains(target)) continue;
                progress.update("Extracting " + e.getName() + "…");
                copyNoClose(z, file(target));
                imported.add(target);
            }
        }
        finish(imported);
        return imported;
    }

    /** Replaces ftl.dat (e.g. a modded one built with a mod manager on a PC). */
    void importFtlDat(Uri uri, Progress progress) throws IOException {
        progress.update("Copying ftl.dat…");
        try (InputStream in = ctx.getContentResolver().openInputStream(uri)) {
            copy(in, file("ftl.dat"));
        }
        finish(List.of("ftl.dat"));
    }

    /** Restores the ftl.dat that came with the Steam download. */
    void restoreVanillaFtlDat(Progress progress) throws IOException {
        progress.update("Restoring vanilla ftl.dat…");
        try (InputStream in = new FileInputStream(file("ftl.dat.vanilla"))) {
            copy(in, file("ftl.dat"));
        }
        finish(List.of("ftl.dat"));
    }

    /**
     * Installs the result of a Steam download (depot layout: FTL, data/FTL.amd64,
     * data/ftl.dat, data/amd64/libsteam_api.so). A modded ftl.dat already in
     * place is kept; the downloaded one is kept as ftl.dat.vanilla.
     */
    void installSteamDownload(File dir, Progress progress) throws IOException {
        File data = new File(dir, "data");
        if (!new File(data, "FTL.amd64").isFile())
            throw new IOException("The download doesn't contain the Linux game (data/FTL.amd64).");
        progress.update("Installing downloaded files…");
        gameDir.mkdirs();
        move(new File(data, "FTL.amd64"), file("FTL.amd64"));
        File lib = new File(data, "amd64/libsteam_api.so");
        if (lib.isFile()) move(lib, file("amd64/libsteam_api.so"));
        File icon = new File(data, ICON);
        if (icon.isFile()) move(icon, file(ICON));
        move(new File(data, "ftl.dat"), file("ftl.dat.vanilla"));
        if (!file("ftl.dat").isFile()) {
            try (InputStream in = new FileInputStream(file("ftl.dat.vanilla"))) {
                copy(in, file("ftl.dat"));
            }
        }
        deleteTree(dir);
        finish(List.of("FTL.amd64"));
    }

    /** Re-detects the build, picks Hyperspace if present, installs the runtime. */
    void finish(List<String> imported) throws IOException {
        installRuntime();
        File exe = file("FTL.amd64");
        for (String n : new String[] { "FTL.amd64", HS_1613, HS_1612, LUA, "amd64/libsteam_api.so" }) {
            File f = file(n);
            if (f.isFile()) f.setExecutable(true, false);
        }
        Properties p = props();
        if (exe.isFile()) {
            String md5 = md5(exe);
            p.setProperty("ftl_md5", md5);
            p.setProperty("build", STEAM_1613_MD5.equals(md5) ? "steam-1.6.13" : "unknown");
        }
        // Hyperspace ships one library per FTL build: Steam is 1.6.13, GOG/Humble 1.6.12
        String hs = "";
        boolean steam = "steam-1.6.13".equals(p.getProperty("build"));
        if (steam && file(HS_1613).isFile()) hs = HS_1613;
        else if (!steam && file(HS_1612).isFile()) hs = HS_1612;
        else if (file(HS_1613).isFile()) hs = HS_1613;
        else if (file(HS_1612).isFile()) hs = HS_1612;
        p.setProperty("hyperspace", hs);
        try (OutputStream out = new FileOutputStream(file("install.properties"))) {
            p.store(out, "FTL launcher install state");
        }
    }

    /** Removes Hyperspace so the game runs vanilla. */
    void removeHyperspace() throws IOException {
        file(HS_1613).delete();
        file(HS_1612).delete();
        finish(List.of());
    }

    private void installRuntime() throws IOException {
        AssetManager am = ctx.getAssets();
        for (String n : new String[] { "libstdc++.so.6", "libgcc_s.so.1" }) {
            File dst = file("x86_64/" + n);
            if (dst.isFile()) continue;
            try (InputStream in = am.open("x86_64/" + n)) {
                copy(in, dst);
            }
        }
    }

    static final String SAVES_PLUGIN = "x86_64/libftldroid_saves.so";

    /**
     * Installs the save-slot plugin (app/saves) from the APK, and returns its path.
     * Runs at each launch, so an app update also updates the plugin in existing installs.
     */
    String installSavesPlugin() throws IOException {
        File dst = file(SAVES_PLUGIN);
        byte[] want;
        try (InputStream in = ctx.getAssets().open(SAVES_PLUGIN)) {
            want = in.readAllBytes();
        }
        if (!dst.isFile() || dst.length() != want.length
                || !java.util.Arrays.equals(want, java.nio.file.Files.readAllBytes(dst.toPath()))) {
            copy(new java.io.ByteArrayInputStream(want), dst);
        }
        return dst.getAbsolutePath();
    }

    // ------------------------------------------------------------- helpers

    private static void copy(InputStream in, File dst) throws IOException {
        dst.getParentFile().mkdirs();
        File tmp = new File(dst.getPath() + ".part");
        try (OutputStream out = new FileOutputStream(tmp)) {
            byte[] buf = new byte[1 << 20];
            int n;
            while ((n = in.read(buf)) > 0) out.write(buf, 0, n);
        }
        if (dst.exists()) dst.delete();
        if (!tmp.renameTo(dst)) throw new IOException("Can't write " + dst.getName());
    }

    private static void copyNoClose(InputStream in, File dst) throws IOException {
        copy(new java.io.FilterInputStream(in) {
            @Override public void close() { }
        }, dst);
    }

    private static void move(File src, File dst) throws IOException {
        if (!src.isFile()) return;
        dst.getParentFile().mkdirs();
        if (dst.exists()) dst.delete();
        if (!src.renameTo(dst)) {
            try (InputStream in = new FileInputStream(src)) { copy(in, dst); }
            src.delete();
        }
    }

    static void deleteTree(File f) {
        File[] kids = f.listFiles();
        if (kids != null) for (File k : kids) deleteTree(k);
        f.delete();
    }

    private static String md5(File f) throws IOException {
        try (InputStream in = new FileInputStream(f)) {
            MessageDigest md = MessageDigest.getInstance("MD5");
            byte[] buf = new byte[1 << 20];
            int n;
            while ((n = in.read(buf)) > 0) md.update(buf, 0, n);
            StringBuilder sb = new StringBuilder();
            for (byte b : md.digest()) sb.append(String.format("%02x", b));
            return sb.toString();
        } catch (java.security.NoSuchAlgorithmException e) {
            throw new IOException(e);
        }
    }
}
