package com.ftldroid.launcher;

import android.content.Context;
import android.database.Cursor;
import android.net.Uri;
import android.provider.OpenableColumns;

import org.json.JSONArray;
import org.json.JSONObject;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.InputStreamReader;
import java.io.OutputStream;
import java.net.HttpURLConnection;
import java.net.URL;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.ArrayList;
import java.util.Enumeration;
import java.util.List;
import java.util.Locale;
import java.util.Properties;
import java.util.regex.Matcher;
import java.util.regex.Pattern;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;
import java.util.zip.ZipInputStream;

/**
 * Mod manager: a list of .ftl/.zip mods (order + on/off) applied to the
 * vanilla ftl.dat with ftlman's patcher (the same engine as the desktop
 * mod manager), plus automatic installation of a matching Hyperspace.
 */
final class ModManager {
    static final class Mod {
        String file;        // file name inside the mods folder
        boolean enabled;

        Mod(String file, boolean enabled) { this.file = file; this.enabled = enabled; }
    }

    interface Progress { void update(String message); }

    private static final String HS_RELEASES =
            "https://api.github.com/repos/FTL-Hyperspace/FTL-Hyperspace/releases?per_page=100";

    private final Context ctx;
    private final GameInstaller installer;
    final File modsDir;
    private final File stateFile;
    private final File hsDir;

    ModManager(Context ctx, GameInstaller installer) {
        this.ctx = ctx.getApplicationContext();
        this.installer = installer;
        modsDir = new File(ctx.getFilesDir(), "mods");
        stateFile = new File(modsDir, "mods.json");
        hsDir = new File(ctx.getFilesDir(), "hyperspace");
        modsDir.mkdirs();
    }

    // ------------------------------------------------------------ mod list

    List<Mod> list() {
        List<Mod> mods = new ArrayList<>();
        try {
            if (stateFile.isFile()) {
                JSONArray a = new JSONArray(new String(Files.readAllBytes(stateFile.toPath()), StandardCharsets.UTF_8));
                for (int i = 0; i < a.length(); i++) {
                    JSONObject o = a.getJSONObject(i);
                    String f = o.getString("file");
                    if (new File(modsDir, f).isFile()) mods.add(new Mod(f, o.optBoolean("enabled", true)));
                }
            }
        } catch (Exception ignored) { }
        // pick up files added outside the app (e.g. adb)
        File[] files = modsDir.listFiles();
        if (files != null) {
            for (File f : files) {
                String n = f.getName();
                String lower = n.toLowerCase(Locale.ROOT);
                if (!f.isFile() || !(lower.endsWith(".ftl") || lower.endsWith(".zip"))) continue;
                boolean known = false;
                for (Mod m : mods) if (m.file.equals(n)) { known = true; break; }
                if (!known) mods.add(new Mod(n, true));
            }
        }
        return mods;
    }

    void save(List<Mod> mods) throws IOException {
        try {
            JSONArray a = new JSONArray();
            for (Mod m : mods) a.put(new JSONObject().put("file", m.file).put("enabled", m.enabled));
            Files.write(stateFile.toPath(), a.toString(1).getBytes(StandardCharsets.UTF_8));
        } catch (org.json.JSONException e) {
            throw new IOException(e);
        }
        markDirty(true);
    }

    /** Copies a picked .ftl/.zip into the mods folder and appends it to the list. */
    String add(Uri uri, Progress p) throws IOException {
        String name = displayName(uri);
        if (name == null) name = "mod.zip";
        String lower = name.toLowerCase(Locale.ROOT);
        if (!(lower.endsWith(".ftl") || lower.endsWith(".zip")))
            throw new IOException("Mods are .ftl or .zip files (\"" + name + "\" isn't).");
        name = name.replace('/', '_');
        p.update("Copying " + name + "…");
        File dst = new File(modsDir, name);
        File tmp = new File(modsDir, name + ".part");
        try (InputStream in = ctx.getContentResolver().openInputStream(uri);
             OutputStream out = new FileOutputStream(tmp)) {
            copy(in, out);
        }
        if (dst.exists()) dst.delete();
        if (!tmp.renameTo(dst)) throw new IOException("Couldn't save " + name);
        try (ZipFile z = new ZipFile(dst)) {
            if (!z.entries().hasMoreElements()) throw new IOException("empty");
        } catch (IOException e) {
            dst.delete();
            throw new IOException("\"" + name + "\" isn't a valid mod archive.");
        }
        List<Mod> mods = list();
        boolean present = false;
        for (Mod m : mods) if (m.file.equals(name)) { present = true; m.enabled = true; }
        if (!present) mods.add(new Mod(name, true));
        save(mods);
        return name;
    }

    void remove(String file) throws IOException {
        List<Mod> mods = list();
        mods.removeIf(m -> m.file.equals(file));
        new File(modsDir, file).delete();
        save(mods);
    }

    private String displayName(Uri uri) {
        try (Cursor c = ctx.getContentResolver().query(uri, new String[] { OpenableColumns.DISPLAY_NAME },
                null, null, null)) {
            if (c != null && c.moveToFirst()) return c.getString(0);
        } catch (Exception ignored) { }
        String path = uri.getLastPathSegment();
        return path == null ? null : path.substring(path.lastIndexOf('/') + 1);
    }

    // ------------------------------------------------------------- state

    private Properties state() {
        return installer.props();
    }

    /**
     * True when the mod list changed since the last successful apply, or when a
     * Hyperspace ftl.dat lacks this version of FTLDroid's touch helper script.
     */
    boolean isDirty() {
        Properties p = state();
        if ("true".equals(p.getProperty("mods_dirty", "false"))) return true;
        return installer.hyperspace() != null && p.getProperty("mods_applied") != null
                && !TOUCH_MOD_VERSION.equals(p.getProperty("touch_mod", ""));
    }

    private void markDirty(boolean dirty) throws IOException {
        installer.setProperty("mods_dirty", dirty ? "true" : "false");
    }

    String appliedSummary() {
        Properties p = state();
        String applied = p.getProperty("mods_applied");
        if (applied == null) return null;
        String hs = p.getProperty("hyperspace_version", "");
        return (applied.isEmpty() ? "No mods (vanilla)" : "Applied: " + applied)
                + (hs.isEmpty() || installer.hyperspace() == null ? "" : "\nHyperspace " + hs);
    }

    // ------------------------------------------------------- Hyperspace scan

    private static final Pattern VERSION_TAG = Pattern.compile("<version>\\s*([^<\\s]+)\\s*</version>");

    static final class HsNeed {
        boolean needed;
        boolean bundlesBaseXml;    // a mod ships its own full data/hyperspace.xml
        String versionReq;         // e.g. "^1.19.0", or null for any
    }

    HsNeed scanForHyperspace(List<Mod> enabled) throws IOException {
        HsNeed need = new HsNeed();
        for (Mod m : enabled) {
            try (ZipFile z = new ZipFile(new File(modsDir, m.file))) {
                Enumeration<? extends ZipEntry> en = z.entries();
                while (en.hasMoreElements()) {
                    ZipEntry e = en.nextElement();
                    String n = e.getName().replace('\\', '/').toLowerCase(Locale.ROOT);
                    if (!n.startsWith("data/hyperspace.xml")) continue;
                    need.needed = true;
                    if (n.equals("data/hyperspace.xml")) need.bundlesBaseXml = true;
                    String text = readSome(z.getInputStream(e), 256 * 1024);
                    Matcher mm = VERSION_TAG.matcher(text);
                    if (mm.find() && need.versionReq == null) need.versionReq = mm.group(1);
                }
            }
        }
        return need;
    }

    private static String readSome(InputStream in, int max) throws IOException {
        try (InputStream i = in) {
            byte[] b = new byte[max];
            int n = 0, r;
            while (n < max && (r = i.read(b, n, max - n)) > 0) n += r;
            return new String(b, 0, n, StandardCharsets.UTF_8);
        }
    }

    // --------------------------------------------------------- semver

    static int[] parseVersion(String v) {
        Matcher m = Pattern.compile("(\\d+)(?:\\.(\\d+))?(?:\\.(\\d+))?").matcher(v);
        if (!m.find()) return null;
        return new int[] {
            Integer.parseInt(m.group(1)),
            m.group(2) == null ? 0 : Integer.parseInt(m.group(2)),
            m.group(3) == null ? 0 : Integer.parseInt(m.group(3)) };
    }

    static int compare(int[] a, int[] b) {
        for (int i = 0; i < 3; i++) if (a[i] != b[i]) return Integer.compare(a[i], b[i]);
        return 0;
    }

    /** Cargo/npm-style requirement check for the forms mods use (^, ~, >=, =, exact). */
    static boolean satisfies(String req, int[] v) {
        if (req == null || req.isEmpty() || req.equals("*")) return true;
        for (String part : req.split(",")) {
            String r = part.trim();
            int[] base = parseVersion(r);
            if (base == null) continue;
            boolean ok;
            if (r.startsWith(">=")) ok = compare(v, base) >= 0;
            else if (r.startsWith(">")) ok = compare(v, base) > 0;
            else if (r.startsWith("<=")) ok = compare(v, base) <= 0;
            else if (r.startsWith("<")) ok = compare(v, base) < 0;
            else if (r.startsWith("=")) ok = compare(v, base) == 0;
            else if (r.startsWith("~")) ok = compare(v, base) >= 0 && v[0] == base[0] && v[1] == base[1];
            else {   // caret (also the default for a bare version)
                if (compare(v, base) < 0) ok = false;
                else if (base[0] > 0) ok = v[0] == base[0];
                else if (base[1] > 0) ok = v[0] == 0 && v[1] == base[1];
                else ok = v[0] == 0 && v[1] == 0 && v[2] == base[2];
            }
            if (!ok) return false;
        }
        return true;
    }

    // ------------------------------------------------- Hyperspace download

    /** Ensures a Hyperspace satisfying req is installed; returns its Hyperspace.ftl. */
    private File ensureHyperspace(String req, Progress p) throws Exception {
        String have = state().getProperty("hyperspace_version", "");
        int[] haveV = have.isEmpty() ? null : parseVersion(have);
        File haveFtl = new File(hsDir, "Hyperspace-" + have + ".ftl");
        if (haveV != null && satisfies(req, haveV) && haveFtl.isFile() && installer.hasHyperspaceLib())
            return haveFtl;

        p.update("Looking up Hyperspace releases…");
        JSONArray releases = new JSONArray(httpGet(HS_RELEASES));
        JSONObject best = null;
        int[] bestV = null;
        String bestUrl = null;
        for (int i = 0; i < releases.length(); i++) {
            JSONObject r = releases.getJSONObject(i);
            if (r.optBoolean("prerelease") || r.optBoolean("draft")) continue;
            int[] v = parseVersion(r.optString("tag_name"));
            if (v == null || !satisfies(req, v)) continue;
            String url = null;
            JSONArray assets = r.getJSONArray("assets");
            for (int k = 0; k < assets.length(); k++) {   // 1.22+: separate Linux zip
                JSONObject a = assets.getJSONObject(k);
                if (a.getString("name").endsWith("-Linux.zip")) url = a.getString("browser_download_url");
            }
            if (url == null) {                              // older: one zip with a Linux/ folder
                for (int k = 0; k < assets.length(); k++) {
                    JSONObject a = assets.getJSONObject(k);
                    String n = a.getString("name");
                    if (n.matches("FTL\\.Hyperspace\\.[0-9.]+\\.zip")) url = a.getString("browser_download_url");
                }
            }
            if (url == null) continue;
            if (bestV == null || compare(v, bestV) > 0) { best = r; bestV = v; bestUrl = url; }
        }
        if (best == null)
            throw new IOException("No Hyperspace release with Linux support matches " + (req == null ? "this mod" : req) + ".");
        String version = bestV[0] + "." + bestV[1] + "." + bestV[2];

        p.update("Downloading Hyperspace " + version + "…");
        File zip = new File(ctx.getCacheDir(), "hyperspace-" + version + ".zip");
        download(bestUrl, zip);

        p.update("Installing Hyperspace " + version + "…");
        hsDir.mkdirs();
        File ftlOut = new File(hsDir, "Hyperspace-" + version + ".ftl");
        boolean gotLib = false, gotFtl = false;
        try (ZipInputStream z = new ZipInputStream(new FileInputStream(zip))) {
            ZipEntry e;
            while ((e = z.getNextEntry()) != null) {
                if (e.isDirectory()) continue;
                String n = e.getName().replace('\\', '/');
                String base = n.substring(n.lastIndexOf('/') + 1);
                if (n.startsWith("Linux/") && (base.endsWith(".amd64.so") || base.startsWith("liblua"))) {
                    installer.writeGameFile(base, z);
                    gotLib |= base.endsWith(".amd64.so");
                } else if (base.equals("Hyperspace.ftl")) {
                    try (OutputStream out = new FileOutputStream(ftlOut)) { copy(z, out); }
                    gotFtl = true;
                }
            }
        }
        zip.delete();
        if (!gotLib) throw new IOException("That Hyperspace release has no Linux files.");
        if (!gotFtl) throw new IOException("That Hyperspace release has no Hyperspace.ftl.");
        installer.setProperty("hyperspace_version", version);
        return ftlOut;
    }

    private static String httpGet(String url) throws IOException {
        HttpURLConnection c = (HttpURLConnection) new URL(url).openConnection();
        c.setRequestProperty("Accept", "application/vnd.github+json");
        c.setRequestProperty("User-Agent", "FTLDroid-launcher");
        c.setConnectTimeout(15000);
        c.setReadTimeout(30000);
        if (c.getResponseCode() != 200) throw new IOException("GitHub returned " + c.getResponseCode());
        try (InputStream in = c.getInputStream()) {
            return new String(in.readAllBytes(), StandardCharsets.UTF_8);
        }
    }

    private static void download(String url, File dst) throws IOException {
        HttpURLConnection c = (HttpURLConnection) new URL(url).openConnection();
        c.setRequestProperty("User-Agent", "FTLDroid-launcher");
        c.setInstanceFollowRedirects(true);
        c.setConnectTimeout(15000);
        c.setReadTimeout(60000);
        if (c.getResponseCode() != 200) throw new IOException("Download failed (" + c.getResponseCode() + ")");
        try (InputStream in = c.getInputStream(); OutputStream out = new FileOutputStream(dst)) {
            copy(in, out);
        }
    }

    // ------------------------------------------------------------- apply

    /**
     * Rebuilds ftl.dat: vanilla + enabled mods in order (plus Hyperspace's own
     * data mod first when a mod needs Hyperspace but doesn't ship its base file).
     */
    void apply(String ftlmanPath, Progress p) throws Exception {
        if (!installer.ensureVanillaBackup())
            throw new IOException("A vanilla ftl.dat is needed to apply mods. Download FTL from Steam, "
                    + "or import the unmodified ftl.dat from your copy.");
        List<Mod> enabled = new ArrayList<>();
        for (Mod m : list()) if (m.enabled) enabled.add(m);

        p.update("Checking mods…");
        HsNeed hs = scanForHyperspace(enabled);
        List<String> args = new ArrayList<>();
        args.add(ftlmanPath);
        args.add("patch");
        args.add("--data-dir");
        args.add(installer.gameDir.getAbsolutePath());
        if (hs.needed) {
            File hsFtl = ensureHyperspace(hs.versionReq, p);
            if (!hs.bundlesBaseXml) args.add(hsFtl.getAbsolutePath());
        }
        for (Mod m : enabled) args.add(new File(modsDir, m.file).getAbsolutePath());
        // FTLDroid's own Hyperspace script (tap a room to move crew) goes last
        if (hs.needed) args.add(buildTouchMod().getAbsolutePath());

        p.update(enabled.isEmpty() ? "Restoring vanilla ftl.dat…" : "Patching ftl.dat with " + enabled.size() + " mod(s)…");
        ProcessBuilder pb = new ProcessBuilder(args);
        pb.redirectErrorStream(true);
        pb.environment().put("HOME", new File(ctx.getFilesDir(), "home").getAbsolutePath());
        pb.environment().put("XDG_CONFIG_HOME", new File(ctx.getFilesDir(), "home/.config").getAbsolutePath());
        pb.environment().put("XDG_DATA_HOME", new File(ctx.getFilesDir(), "home/.local/share").getAbsolutePath());
        pb.environment().put("TMPDIR", ctx.getCacheDir().getAbsolutePath());
        pb.environment().put("RUST_LOG", "info");
        pb.environment().put("NO_COLOR", "1");
        Process proc = pb.start();
        StringBuilder tail = new StringBuilder();
        try (BufferedReader r = new BufferedReader(new InputStreamReader(proc.getInputStream(), StandardCharsets.UTF_8))) {
            String line;
            while ((line = r.readLine()) != null) {
                String clean = line.replaceAll("\u001B\\[[0-9;]*m", "").trim();
                if (clean.isEmpty()) continue;
                android.util.Log.i("ftlman", clean);
                tail.append(clean).append('\n');
                if (tail.length() > 4000) tail.delete(0, tail.length() - 4000);
                p.update(clean.length() > 160 ? clean.substring(0, 160) + "…" : clean);
            }
        }
        int code = proc.waitFor();
        if (code != 0) {
            String t = tail.toString().trim();
            int cut = t.lastIndexOf('\n', Math.max(0, t.length() - 600));
            throw new IOException("Patching failed:\n" + (cut > 0 ? t.substring(cut + 1) : t));
        }

        installer.setHyperspaceEnabled(hs.needed);
        installer.setProperty("touch_mod", hs.needed ? TOUCH_MOD_VERSION : "");
        StringBuilder names = new StringBuilder();
        for (Mod m : enabled) names.append(names.length() > 0 ? ", " : "").append(m.file);
        installer.setProperty("mods_applied", names.toString());
        markDirty(false);
        installer.finish(List.of());
    }

    // ---------------------------------------------------------- touch helper

    /** Bump when assets/touchmod changes, so existing installs re-apply. */
    static final String TOUCH_MOD_VERSION = "5";
    private static final String TOUCH_MOD_ASSETS = "touchmod";

    /** Packs assets/touchmod/ into a mod zip ftlman can apply. */
    private File buildTouchMod() throws IOException {
        File out = new File(ctx.getCacheDir(), "FTLDroid touch helper.zip");
        try (java.util.zip.ZipOutputStream z = new java.util.zip.ZipOutputStream(new FileOutputStream(out))) {
            addAssetDir(z, TOUCH_MOD_ASSETS, "");
        }
        return out;
    }

    private void addAssetDir(java.util.zip.ZipOutputStream z, String assetPath, String zipPath) throws IOException {
        String[] children = ctx.getAssets().list(assetPath);
        if (children == null || children.length == 0) {
            z.putNextEntry(new ZipEntry(zipPath));
            try (InputStream in = ctx.getAssets().open(assetPath)) { copy(in, z); }
            z.closeEntry();
            return;
        }
        for (String c : children)
            addAssetDir(z, assetPath + "/" + c, zipPath.isEmpty() ? c : zipPath + "/" + c);
    }

    private static void copy(InputStream in, OutputStream out) throws IOException {
        byte[] buf = new byte[1 << 20];
        int n;
        while ((n = in.read(buf)) > 0) out.write(buf, 0, n);
    }
}
