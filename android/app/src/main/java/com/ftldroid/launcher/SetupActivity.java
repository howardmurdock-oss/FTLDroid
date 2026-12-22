package com.ftldroid.launcher;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Intent;
import android.graphics.Bitmap;
import android.graphics.Color;
import android.net.Uri;
import android.os.Bundle;
import android.text.InputType;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.EditText;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.ScrollView;
import android.widget.TextView;

import com.google.zxing.BarcodeFormat;
import com.google.zxing.common.BitMatrix;
import com.google.zxing.qrcode.QRCodeWriter;

import java.io.File;
import java.util.List;
import java.util.concurrent.CompletableFuture;

import in.dragonbra.javasteam.steam.authentication.AuthPollResult;

/**
 * First screen: install FTL from the user's own copy (Steam sign-in download
 * or imported files), manage mods' ftl.dat, and start the game.
 */
public class SetupActivity extends Activity {
    private static final int REQ_TREE = 1, REQ_ZIP = 2, REQ_DAT = 3, REQ_MOD = 4;

    static {
        System.loadLibrary("ftlutil");
    }
    private static native boolean nativeChdir(String path);

    private GameInstaller installer;
    private ModManager mods;
    private LinearLayout modsList;
    private TextView modsStatus;
    private Button applyButton;
    private TokenStore tokens;
    private TextView statusText, workText;
    private ProgressBar progressBar;
    private Button playButton, updateButton, signOutButton, restoreDatButton, removeHsButton, shortcutButton;
    private boolean shortcutPublished;
    private LinearLayout actions;
    private volatile boolean busy;
    private volatile Thread worker;
    private volatile Throwable backgroundFailure;
    private AlertDialog qrDialog;
    private ImageView qrImage;

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        installer = new GameInstaller(this);
        mods = new ModManager(this, installer);
        tokens = new TokenStore(this);
        installCrashGuard();
        buildUi();
        refresh();
        // installs from earlier test builds have no install.properties yet
        if (installer.isInstalled() && !installer.file("install.properties").isFile())
            runWork(() -> installer.finish(List.of()));
        playIfAsked(getIntent());
    }

    @Override
    protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        setIntent(intent);
        playIfAsked(intent);
    }

    /** The home-screen shortcut sends us here when the game can't start directly (PlayActivity). */
    private void playIfAsked(Intent intent) {
        if (intent == null || !intent.getBooleanExtra(PlayActivity.EXTRA_PLAY, false)) return;
        intent.removeExtra(PlayActivity.EXTRA_PLAY);
        if (installer.isInstalled() && !busy) play();
    }

    /**
     * Once the game files (with their icon) are installed: keeps the shortcut current,
     * and offers it for the home screen the first time.
     */
    private void updateShortcut() {
        boolean available = HomeShortcut.available(installer);
        shortcutButton.setVisibility(available ? View.VISIBLE : View.GONE);
        if (!available || busy || !installer.isInstalled()) return;
        if (!shortcutPublished) {
            HomeShortcut.publish(this, installer);
            shortcutPublished = true;
        }
        android.content.SharedPreferences prefs = getSharedPreferences("input", MODE_PRIVATE);
        if (!prefs.getBoolean("shortcut_offered", false)) {
            prefs.edit().putBoolean("shortcut_offered", true).apply();
            if (!HomeShortcut.pinned(this)) HomeShortcut.requestPin(this, installer);
        }
    }

    // ------------------------------------------------------------------ UI

    private int dp(float v) {
        return Math.round(TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_DIP, v,
                getResources().getDisplayMetrics()));
    }

    private TextView text(String s, float size, boolean bold) {
        TextView t = new TextView(this);
        t.setText(s);
        t.setTextSize(TypedValue.COMPLEX_UNIT_SP, size);
        t.setTextColor(Color.WHITE);
        if (bold) t.setTypeface(t.getTypeface(), android.graphics.Typeface.BOLD);
        t.setPadding(0, dp(8), 0, dp(4));
        return t;
    }

    private Button button(String label, View.OnClickListener l) {
        Button b = new Button(this);
        b.setText(label);
        b.setAllCaps(false);
        b.setOnClickListener(l);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        lp.topMargin = dp(6);
        b.setLayoutParams(lp);
        return b;
    }

    private void buildUi() {
        ScrollView scroll = new ScrollView(this);
        scroll.setBackgroundColor(0xff10141c);
        LinearLayout col = new LinearLayout(this);
        col.setOrientation(LinearLayout.VERTICAL);
        int pad = dp(24);
        col.setPadding(pad, pad, pad, pad);
        scroll.addView(col);

        col.addView(text("FTL: Faster Than Light — Android launcher", 24, true));
        statusText = text("", 15, false);
        col.addView(statusText);

        playButton = button("Play", v -> play());
        playButton.setTextSize(TypedValue.COMPLEX_UNIT_SP, 20);
        col.addView(playButton);

        workText = text("", 14, false);
        workText.setTextColor(0xffb8c4d6);
        col.addView(workText);
        progressBar = new ProgressBar(this, null, android.R.attr.progressBarStyleHorizontal);
        progressBar.setMax(1000);
        progressBar.setVisibility(View.GONE);
        col.addView(progressBar);

        actions = new LinearLayout(this);
        actions.setOrientation(LinearLayout.VERTICAL);
        col.addView(actions);

        actions.addView(text("Get the game files (from your own copy)", 18, true));
        actions.addView(text("Steam downloads the Linux version of FTL, which this launcher runs.", 14, false));
        updateButton = button("", v -> steamWithSavedToken());
        actions.addView(updateButton);
        actions.addView(button("Sign in with Steam — QR code (Steam mobile app)", v -> steamWithQr()));
        actions.addView(button("Sign in with Steam — account name and password", v -> askPassword()));
        signOutButton = button("Sign out of Steam", v -> {
            tokens.clear();
            refresh();
        });
        actions.addView(signOutButton);
        actions.addView(text("Or import files you already have: a Linux FTL folder or zip "
                + "(Steam, GOG or Humble), optionally with the Hyperspace Linux files "
                + "(Hyperspace.1.6.1x.amd64.so, liblua5.3.so.0).", 14, false));
        actions.addView(button("Import from a folder…", v -> pick(REQ_TREE)));
        actions.addView(button("Import from a zip…", v -> pick(REQ_ZIP)));

        actions.addView(text("Mods", 18, true));
        actions.addView(text("Add .ftl or .zip mods, set their order (top is applied first) and tap "
                + "Apply. Mods that need Hyperspace get a matching version installed automatically.", 14, false));
        modsStatus = text("", 14, false);
        modsStatus.setTextColor(0xffb8c4d6);
        actions.addView(modsStatus);
        modsList = new LinearLayout(this);
        modsList.setOrientation(LinearLayout.VERTICAL);
        actions.addView(modsList);
        actions.addView(button("Add mods (.ftl / .zip)…", v -> pick(REQ_MOD)));
        applyButton = button("Apply mods", v -> applyMods(null));
        actions.addView(applyButton);

        actions.addView(text("Advanced", 18, true));
        android.widget.CheckBox consoleBox = new android.widget.CheckBox(this);
        consoleBox.setText("Show a Console button in game (opens the Hyperspace command console "
                + "with the on-screen keyboard; with a keyboard, press \\ instead)");
        consoleBox.setTextColor(Color.WHITE);
        consoleBox.setChecked(getSharedPreferences("input", MODE_PRIVATE).getBoolean("console_button", false));
        // commit(): the game runs in another process and reads this when it starts
        consoleBox.setOnCheckedChangeListener((v, on) -> getSharedPreferences("input", MODE_PRIVATE)
                .edit().putBoolean("console_button", on).commit());
        actions.addView(consoleBox);
        android.widget.CheckBox tapMoveBox = new android.widget.CheckBox(this);
        tapMoveBox.setText("Tap a room to move selected crew there (instead of holding for a "
                + "right-click; needs Hyperspace)");
        tapMoveBox.setTextColor(Color.WHITE);
        tapMoveBox.setChecked(getSharedPreferences("input", MODE_PRIVATE).getBoolean("tap_moves_crew", true));
        tapMoveBox.setOnCheckedChangeListener((v, on) -> getSharedPreferences("input", MODE_PRIVATE)
                .edit().putBoolean("tap_moves_crew", on).commit());
        actions.addView(tapMoveBox);
        android.widget.CheckBox savesBox = new android.widget.CheckBox(this);
        savesBox.setText("Save slots: add SAVE/LOAD to the pause menu and LOAD GAME to the "
                + "game-over screen, with 8 slots a lost run doesn't delete");
        savesBox.setTextColor(Color.WHITE);
        savesBox.setChecked(getSharedPreferences("input", MODE_PRIVATE).getBoolean("save_slots", false));
        savesBox.setOnCheckedChangeListener((v, on) -> getSharedPreferences("input", MODE_PRIVATE)
                .edit().putBoolean("save_slots", on).commit());
        actions.addView(savesBox);
        actions.addView(button("Replace ftl.dat with a pre-built one…", v -> pick(REQ_DAT)));
        restoreDatButton = button("Restore vanilla ftl.dat", v -> runWork(() ->
                installer.restoreVanillaFtlDat(this::work)));
        actions.addView(restoreDatButton);
        removeHsButton = button("Remove Hyperspace (play vanilla)", v -> runWork(installer::removeHyperspace));
        actions.addView(removeHsButton);
        shortcutButton = button("Add an FTL shortcut to the home screen (opens the game directly)", v -> {
            if (!HomeShortcut.requestPin(this, installer))
                workText.setText("This home screen doesn't support adding shortcuts.");
        });
        actions.addView(shortcutButton);

        TextView notice = text("No game files are included in this app. Steam sign-in talks to Valve's "
                + "servers directly; your password is never stored. Third-party notices: "
                + "assets/licenses/THIRD_PARTY_NOTICES.txt.", 12, false);
        notice.setTextColor(0xff8090a8);
        actions.addView(notice);

        setContentView(scroll);
    }

    private void refresh() {
        boolean installed = installer.isInstalled();
        statusText.setText(installer.describe());
        playButton.setEnabled(installed && !busy);
        boolean signedIn = tokens.hasToken();
        updateButton.setVisibility(signedIn ? View.VISIBLE : View.GONE);
        updateButton.setText((installed ? "Update FTL from Steam" : "Download FTL from Steam")
                + (signedIn ? " (signed in as " + tokens.accountName() + ")" : ""));
        signOutButton.setVisibility(signedIn ? View.VISIBLE : View.GONE);
        restoreDatButton.setVisibility(installer.file("ftl.dat.vanilla").isFile() ? View.VISIBLE : View.GONE);
        removeHsButton.setVisibility(installer.hyperspace() != null ? View.VISIBLE : View.GONE);
        for (int i = 0; i < actions.getChildCount(); i++) actions.getChildAt(i).setEnabled(!busy);
        refreshMods();
        updateShortcut();
        if (busy) getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        else getWindow().clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
    }

    private void work(String message) {
        runOnUiThread(() -> workText.setText(message));
    }

    /** Download progress; the downloader reports a fraction (0..1) per depot. */
    private void progress(float fraction) {
        float f = Math.max(0f, Math.min(1f, fraction));
        runOnUiThread(() -> {
            progressBar.setVisibility(View.VISIBLE);
            progressBar.setIndeterminate(false);
            progressBar.setProgress(Math.round(f * 1000));
            workText.setText(String.format(java.util.Locale.US, "Downloading FTL (Linux) from Steam… %d%%",
                    Math.round(f * 100)));
        });
    }

    /** Busy without a known percentage (connecting, signing in, copying…). */
    private void showIndeterminate() {
        runOnUiThread(() -> {
            progressBar.setVisibility(View.VISIBLE);
            progressBar.setIndeterminate(true);
        });
    }

    private void play() {
        if (mods.isDirty() && !busy) {
            new AlertDialog.Builder(this)
                    .setTitle("Apply mod changes?")
                    .setMessage("Your mod list changed since mods were last applied.")
                    .setPositiveButton("Apply, then play", (d, w) -> applyMods(this::launchGame))
                    .setNegativeButton("Play without applying", (d, w) -> launchGame())
                    .show();
            return;
        }
        launchGame();
    }

    private void launchGame() {
        startActivity(new Intent(this, GameActivity.class));
    }

    // ----------------------------------------------------------------- mods

    private void applyMods(Runnable then) {
        String ftlman = new File(getApplicationInfo().nativeLibraryDir, "libftlman.so").getAbsolutePath();
        runWork(() -> {
            mods.apply(ftlman, this::work);
            if (then != null) runOnUiThread(then);
        });
    }

    private void refreshMods() {
        modsList.removeAllViews();
        List<ModManager.Mod> list = mods.list();
        for (int i = 0; i < list.size(); i++) {
            final int idx = i;
            ModManager.Mod m = list.get(i);
            LinearLayout row = new LinearLayout(this);
            row.setOrientation(LinearLayout.HORIZONTAL);
            row.setGravity(Gravity.CENTER_VERTICAL);
            android.widget.CheckBox cb = new android.widget.CheckBox(this);
            cb.setChecked(m.enabled);
            cb.setText(m.file + String.format(java.util.Locale.US, "  (%.1f MB)",
                    new File(mods.modsDir, m.file).length() / 1048576.0));
            cb.setTextColor(Color.WHITE);
            cb.setEnabled(!busy);
            cb.setOnCheckedChangeListener((v, on) -> editMods(l -> l.get(idx).enabled = on));
            row.addView(cb, new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f));
            row.addView(smallButton("▲", idx > 0, () -> editMods(l -> l.add(idx - 1, l.remove(idx)))));
            row.addView(smallButton("▼", idx < list.size() - 1, () -> editMods(l -> l.add(idx + 1, l.remove(idx)))));
            row.addView(smallButton("✕", true, () -> new AlertDialog.Builder(this)
                    .setTitle("Remove mod?")
                    .setMessage("Remove " + m.file + " from the app? (Apply afterwards to update the game.)")
                    .setPositiveButton("Remove", (d, w) -> runWork(() -> mods.remove(m.file)))
                    .setNegativeButton("Cancel", null)
                    .show()));
            modsList.addView(row);
        }
        String applied = mods.appliedSummary();
        String status = list.isEmpty() ? "No mods added." : "";
        if (applied != null) status += (status.isEmpty() ? "" : "\n") + applied;
        if (mods.isDirty()) status += (status.isEmpty() ? "" : "\n") + "Changes not applied yet.";
        modsStatus.setText(status);
        applyButton.setEnabled(!busy && installer.isInstalled());
        applyButton.setText(list.isEmpty() ? "Apply (vanilla, no mods)" : "Apply mods");
    }

    private Button smallButton(String label, boolean enabled, Runnable action) {
        Button b = new Button(this);
        b.setText(label);
        b.setEnabled(enabled && !busy);
        b.setOnClickListener(v -> action.run());
        b.setLayoutParams(new LinearLayout.LayoutParams(dp(64), LinearLayout.LayoutParams.WRAP_CONTENT));
        return b;
    }

    private interface ModEdit { void apply(List<ModManager.Mod> list); }

    private void editMods(ModEdit edit) {
        try {
            List<ModManager.Mod> list = mods.list();
            edit.apply(list);
            mods.save(list);
        } catch (Exception e) {
            workText.setText("Failed: " + e.getMessage());
        }
        refreshMods();
    }

    // ---------------------------------------------------------- background

    /**
     * The Steam libraries run work on their own background threads; an error
     * there would otherwise close the app. Report it and cancel the task instead.
     */
    private void installCrashGuard() {
        Thread.UncaughtExceptionHandler previous = Thread.getDefaultUncaughtExceptionHandler();
        Thread.setDefaultUncaughtExceptionHandler((t, e) -> {
            if (t == android.os.Looper.getMainLooper().getThread() || worker == null) {
                if (previous != null) previous.uncaughtException(t, e);
                return;
            }
            android.util.Log.e("FTLDroid", "background task failed", e);
            backgroundFailure = e;
            Thread w = worker;
            if (w != null) w.interrupt();
        });
    }

    private static String rootMessage(Throwable e) {
        Throwable c = e;
        while (c.getCause() != null && c.getCause() != c) c = c.getCause();
        String m = c.getMessage();
        return m != null ? m : c.toString();
    }

    interface Work { void run() throws Exception; }

    private void runWork(Work w) {
        if (busy) return;
        busy = true;
        refresh();
        showIndeterminate();
        backgroundFailure = null;
        Thread t = new Thread(() -> {
            String done;
            try {
                w.run();
                done = backgroundFailure == null ? "Done." : "Failed: " + rootMessage(backgroundFailure);
            } catch (Exception e) {
                Throwable why = backgroundFailure != null ? backgroundFailure : e;
                done = "Failed: " + rootMessage(why);
            } finally {
                worker = null;
            }
            final String msg = done;
            runOnUiThread(() -> {
                busy = false;
                dismissQr();
                progressBar.setVisibility(View.GONE);
                workText.setText(msg);
                refresh();
            });
        }, "ftl-setup");
        worker = t;
        t.start();
    }

    // ---------------------------------------------------------------- Steam

    private final SteamSession.Listener steamListener = new SteamSession.Listener() {
        @Override public void status(String message) { work(message); }
        @Override public void qrCode(String url) { runOnUiThread(() -> showQr(url)); }
        @Override public void confirmInApp() { work("Approve the sign-in in your Steam mobile app…"); }
        @Override public void progress(float percent) { SetupActivity.this.progress(percent); }
        @Override public CompletableFuture<String> askCode(String prompt, boolean wrong) {
            CompletableFuture<String> f = new CompletableFuture<>();
            runOnUiThread(() -> {
                EditText input = new EditText(SetupActivity.this);
                input.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_CAP_CHARACTERS);
                new AlertDialog.Builder(SetupActivity.this)
                        .setTitle(wrong ? "That code was wrong — try again" : "Steam Guard")
                        .setMessage(prompt)
                        .setView(input)
                        .setCancelable(false)
                        .setPositiveButton("OK", (d, w) -> f.complete(input.getText().toString().trim()))
                        .setNegativeButton("Cancel", (d, w) -> f.cancel(true))
                        .show();
            });
            return f;
        }
    };

    private interface SignIn { AuthPollResult run(SteamSession s) throws Exception; }

    /** Connect, sign in (or reuse the saved token), download, install. */
    private void steamFlow(SignIn signIn) {
        runWork(() -> {
            File work = new File(getFilesDir(), "steam");
            work.mkdirs();
            nativeChdir(work.getAbsolutePath());   // the downloader keeps state in relative paths
            try (SteamSession s = connectWithRetry()) {
                String account, token;
                if (signIn == null) {
                    account = tokens.accountName();
                    token = tokens.token();
                    if (token == null) throw new Exception("Please sign in again.");
                } else {
                    AuthPollResult r = signIn.run(s);
                    account = r.getAccountName();
                    token = r.getRefreshToken();
                    tokens.save(account, token);
                    runOnUiThread(this::dismissQr);
                }
                work("Signed in as " + account + ". Checking your games…");
                try {
                    s.logOn(account, token);
                } catch (Exception e) {
                    if (signIn == null) tokens.clear();   // saved token no longer valid
                    throw e;
                }
                File dl = new File(work, "download");
                GameInstaller.deleteTree(dl);
                work("Downloading FTL (Linux) from Steam…");
                // The downloader doesn't report per-chunk progress; show the
                // amount downloaded so far instead.
                Thread monitor = new Thread(() -> {
                    try {
                        while (!Thread.currentThread().isInterrupted()) {
                            long mb = folderSize(dl) / 1048576L;
                            if (mb > 0) work("Downloading FTL (Linux) from Steam… " + mb + " MB");
                            Thread.sleep(1000);
                        }
                    } catch (InterruptedException ignored) {
                    }
                }, "ftl-download-progress");
                monitor.start();
                try {
                    s.downloadLinuxFtl(dl, steamListener);
                } finally {
                    monitor.interrupt();
                }
                installer.installSteamDownload(dl, this::work);
            }
        });
    }

    /** Steam's connection servers occasionally reset; try a few (JavaSteam picks another). */
    private SteamSession connectWithRetry() throws Exception {
        for (int attempt = 1; ; attempt++) {
            work(attempt == 1 ? "Connecting to Steam…" : "Steam connection dropped; retrying (" + attempt + "/3)…");
            SteamSession s = new SteamSession();
            try {
                s.connect();
                return s;
            } catch (Exception e) {
                s.close();
                if (attempt >= 3) throw e;
                Thread.sleep(2000);
            }
        }
    }

    private static long folderSize(File f) {
        if (f.isFile()) return f.length();
        long total = 0;
        File[] kids = f.listFiles();
        if (kids != null) for (File k : kids) total += folderSize(k);
        return total;
    }

    private void steamWithSavedToken() { steamFlow(null); }

    private void steamWithQr() {
        steamFlow(s -> s.signInWithQr(steamListener));
    }

    private void askPassword() {
        LinearLayout box = new LinearLayout(this);
        box.setOrientation(LinearLayout.VERTICAL);
        box.setPadding(dp(20), dp(8), dp(20), 0);
        EditText user = new EditText(this);
        user.setHint("Steam account name");
        user.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_VISIBLE_PASSWORD);
        EditText pass = new EditText(this);
        pass.setHint("Password");
        pass.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_PASSWORD);
        box.addView(user);
        box.addView(pass);
        new AlertDialog.Builder(this)
                .setTitle("Sign in with Steam")
                .setMessage("Your password goes only to Steam and is not stored.")
                .setView(box)
                .setPositiveButton("Sign in", (d, w) -> {
                    String u = user.getText().toString().trim(), p = pass.getText().toString();
                    if (!u.isEmpty() && !p.isEmpty())
                        steamFlow(s -> s.signInWithPassword(u, p, steamListener));
                })
                .setNegativeButton("Cancel", null)
                .show();
    }

    private void showQr(String url) {
        Bitmap bmp = qrBitmap(url, dp(260));
        if (qrDialog == null) {
            qrImage = new ImageView(this);
            qrImage.setPadding(dp(16), dp(16), dp(16), dp(16));
            qrImage.setBackgroundColor(Color.WHITE);
            LinearLayout box = new LinearLayout(this);
            box.setGravity(Gravity.CENTER);
            box.setPadding(dp(16), dp(16), dp(16), dp(16));
            box.addView(qrImage);
            qrDialog = new AlertDialog.Builder(this)
                    .setTitle("Scan with the Steam mobile app")
                    .setMessage("In the Steam app, tap the shield (Steam Guard) and choose \"Scan a QR code\".")
                    .setView(box)
                    .setCancelable(false)
                    .create();
            qrDialog.show();
        }
        qrImage.setImageBitmap(bmp);
        work("Waiting for you to approve the sign-in in the Steam app…");
    }

    private void dismissQr() {
        if (qrDialog != null) {
            qrDialog.dismiss();
            qrDialog = null;
        }
    }

    private static Bitmap qrBitmap(String text, int size) {
        try {
            BitMatrix m = new QRCodeWriter().encode(text, BarcodeFormat.QR_CODE, size, size);
            Bitmap b = Bitmap.createBitmap(size, size, Bitmap.Config.RGB_565);
            for (int y = 0; y < size; y++)
                for (int x = 0; x < size; x++)
                    b.setPixel(x, y, m.get(x, y) ? Color.BLACK : Color.WHITE);
            return b;
        } catch (Exception e) {
            return Bitmap.createBitmap(1, 1, Bitmap.Config.RGB_565);
        }
    }

    // --------------------------------------------------------------- import

    private void pick(int req) {
        Intent i;
        if (req == REQ_TREE) {
            i = new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE);
        } else {
            i = new Intent(Intent.ACTION_OPEN_DOCUMENT);
            i.addCategory(Intent.CATEGORY_OPENABLE);
            i.setType(req == REQ_ZIP ? "application/zip" : "*/*");
            if (req == REQ_MOD) i.putExtra(Intent.EXTRA_ALLOW_MULTIPLE, true);
        }
        startActivityForResult(i, req);
    }

    @Override
    protected void onActivityResult(int req, int result, Intent data) {
        super.onActivityResult(req, result, data);
        if (result != RESULT_OK || data == null) return;
        if (req == REQ_MOD) {
            List<Uri> uris = new java.util.ArrayList<>();
            if (data.getClipData() != null)
                for (int k = 0; k < data.getClipData().getItemCount(); k++) uris.add(data.getClipData().getItemAt(k).getUri());
            else if (data.getData() != null) uris.add(data.getData());
            runWork(() -> {
                List<String> added = new java.util.ArrayList<>();
                for (Uri u : uris) added.add(mods.add(u, this::work));
                work("Added: " + String.join(", ", added) + ". Tap Apply mods when ready.");
            });
            return;
        }
        if (data.getData() == null) return;
        Uri uri = data.getData();
        runWork(() -> {
            List<String> got;
            switch (req) {
                case REQ_TREE: got = installer.importTree(uri, this::work); break;
                case REQ_ZIP:  got = installer.importZip(uri, this::work); break;
                default:       installer.importFtlDat(uri, this::work); got = List.of("ftl.dat"); break;
            }
            if (got.isEmpty())
                throw new Exception("No FTL Linux files found there (looking for FTL.amd64, ftl.dat, "
                        + "amd64/libsteam_api.so, Hyperspace files).");
            work("Imported: " + String.join(", ", got));
        });
    }
}
