package com.ftldroid.launcher;

import java.io.Closeable;
import java.io.File;
import java.util.List;
import java.util.concurrent.CompletableFuture;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.TimeoutException;

import android.util.Log;

import in.dragonbra.javasteam.depotdownloader.DepotDownloader;
import in.dragonbra.javasteam.depotdownloader.IDownloadListener;
import in.dragonbra.javasteam.depotdownloader.data.AppItem;
import in.dragonbra.javasteam.depotdownloader.data.DownloadItem;
import in.dragonbra.javasteam.enums.EResult;
import in.dragonbra.javasteam.steam.authentication.AuthPollResult;
import in.dragonbra.javasteam.steam.authentication.AuthSessionDetails;
import in.dragonbra.javasteam.steam.authentication.CredentialsAuthSession;
import in.dragonbra.javasteam.steam.authentication.IAuthenticator;
import in.dragonbra.javasteam.steam.authentication.QrAuthSession;
import in.dragonbra.javasteam.steam.authentication.SteamAuthentication;
import in.dragonbra.javasteam.steam.handlers.steamapps.License;
import in.dragonbra.javasteam.steam.handlers.steamapps.callback.LicenseListCallback;
import in.dragonbra.javasteam.steam.handlers.steamuser.LogOnDetails;
import in.dragonbra.javasteam.steam.handlers.steamuser.SteamUser;
import in.dragonbra.javasteam.steam.handlers.steamuser.callback.LoggedOnCallback;
import in.dragonbra.javasteam.steam.steamclient.SteamClient;
import in.dragonbra.javasteam.steam.steamclient.callbackmgr.CallbackManager;
import in.dragonbra.javasteam.steam.steamclient.callbacks.ConnectedCallback;
import in.dragonbra.javasteam.steam.steamclient.callbacks.DisconnectedCallback;
import in.dragonbra.javasteam.util.log.LogListener;
import in.dragonbra.javasteam.util.log.LogManager;

/**
 * One Steam connection: sign in (QR code, password, or saved token) and
 * download FTL's Linux depot from Valve's CDN for the signed-in account.
 * All methods block; call them from a worker thread.
 */
final class SteamSession implements Closeable {
    static final int FTL_APP_ID = 212680;

    interface Listener {
        void status(String message);
        /** New QR code to show (Steam rotates it periodically). */
        void qrCode(String challengeUrl);
        /** Ask the user for a code; complete the future with it. */
        CompletableFuture<String> askCode(String prompt, boolean previousWasWrong);
        /** The user can approve the sign-in in the Steam mobile app. */
        void confirmInApp();
        void progress(float percent);
    }

    private final SteamClient client = new SteamClient();
    private final CallbackManager manager = new CallbackManager(client);
    private final SteamUser user = client.getHandler(SteamUser.class);
    private final CompletableFuture<Void> connected = new CompletableFuture<>();
    private CompletableFuture<Void> loggedOn = new CompletableFuture<>();
    private final CompletableFuture<List<License>> licenses = new CompletableFuture<>();
    private volatile boolean running = true;
    private volatile String lastError;

    static {
        // Android registers its own cut-down BouncyCastle under the name "BC"
        // (no SHA-1 among others). JavaSteam asks for provider "BC", so replace
        // it with the full library before JavaSteam's crypto helper loads.
        java.security.Security.removeProvider("BC");
        java.security.Security.insertProviderAt(
                new org.bouncycastle.jce.provider.BouncyCastleProvider(), 1);
    }

    private static boolean sLogInstalled;

    /** Route JavaSteam's own log messages to Android's log (tag "JavaSteam"). */
    private static synchronized void installLogging() {
        if (sLogInstalled) return;
        sLogInstalled = true;
        LogManager.addListener(new LogListener() {
            @Override public void onLog(Class<?> c, String msg, Throwable t) {
                Log.d("JavaSteam", c.getSimpleName() + ": " + msg, t);
            }
            @Override public void onError(Class<?> c, String msg, Throwable t) {
                Log.e("JavaSteam", c.getSimpleName() + ": " + msg, t);
            }
        });
    }

    SteamSession() {
        installLogging();
        manager.subscribe(ConnectedCallback.class, cb -> connected.complete(null));
        manager.subscribe(DisconnectedCallback.class, cb -> {
            Exception e = new Exception("Disconnected from Steam.");
            connected.completeExceptionally(e);
            loggedOn.completeExceptionally(e);
            licenses.completeExceptionally(e);
        });
        manager.subscribe(LoggedOnCallback.class, cb -> {
            if (cb.getResult() == EResult.OK) loggedOn.complete(null);
            else loggedOn.completeExceptionally(new Exception(friendly(cb.getResult())));
        });
        manager.subscribe(LicenseListCallback.class, cb -> {
            if (cb.getResult() == EResult.OK) licenses.complete(cb.getLicenseList());
            else licenses.completeExceptionally(new Exception("Steam didn't return the account's games."));
        });
        Thread t = new Thread(() -> {
            while (running) manager.runWaitCallbacks(500L);
        }, "steam-callbacks");
        t.setDaemon(true);
        t.start();
    }

    void connect() throws Exception {
        client.connect();
        connected.get(30, TimeUnit.SECONDS);
    }

    private AuthSessionDetails details() {
        AuthSessionDetails d = new AuthSessionDetails();
        d.deviceFriendlyName = "FTL Android launcher";
        d.persistentSession = true;
        return d;
    }

    /** Sign in by scanning a QR code with the Steam mobile app. */
    AuthPollResult signInWithQr(Listener l) throws Exception {
        SteamAuthentication auth = new SteamAuthentication(client);
        QrAuthSession s = auth.beginAuthSessionViaQR(details()).get();
        s.setChallengeUrlChanged(session -> l.qrCode(session.getChallengeUrl()));
        l.qrCode(s.getChallengeUrl());
        return s.pollingWaitForResult().get();
    }

    /** Sign in with account name and password (and a Steam Guard code if asked). */
    AuthPollResult signInWithPassword(String account, String password, Listener l) throws Exception {
        SteamAuthentication auth = new SteamAuthentication(client);
        AuthSessionDetails d = details();
        d.username = account;
        d.password = password;
        d.authenticator = new IAuthenticator() {
            @Override
            public CompletableFuture<String> getDeviceCode(boolean previousCodeWasIncorrect) {
                return l.askCode("Enter the Steam Guard code from your Steam mobile app.",
                        previousCodeWasIncorrect);
            }

            @Override
            public CompletableFuture<String> getEmailCode(String email, boolean previousCodeWasIncorrect) {
                return l.askCode("Enter the Steam Guard code sent to " + (email == null ? "your email" : email) + ".",
                        previousCodeWasIncorrect);
            }

            @Override
            public CompletableFuture<Boolean> acceptDeviceConfirmation() {
                l.confirmInApp();
                return CompletableFuture.completedFuture(true);
            }
        };
        CredentialsAuthSession s = auth.beginAuthSessionViaCredentials(d).get();
        return s.pollingWaitForResult().get();
    }

    /** Logs on with a refresh token (from sign-in or saved), then loads licences. */
    void logOn(String account, String refreshToken) throws Exception {
        LogOnDetails d = new LogOnDetails();
        d.setUsername(account);
        d.setAccessToken(refreshToken);
        d.setShouldRememberPassword(true);
        d.setLoginID(0x46544c);   // arbitrary, distinguishes this client's session
        user.logOn(d);
        loggedOn.get(60, TimeUnit.SECONDS);
        licenses.get(60, TimeUnit.SECONDS);
    }

    /** Downloads FTL's Linux 64-bit depots into dir. Requires the account to own FTL. */
    void downloadLinuxFtl(File dir, Listener l) throws Exception {
        dir.mkdirs();
        lastError = null;
        try (DepotDownloader dd = new DepotDownloader(client, licenses.get(), true, false, 8, 4)) {
            dd.addListener(new IDownloadListener() {
                @Override public void onItemAdded(DownloadItem item) { }
                @Override public void onDownloadStarted(DownloadItem item) { l.status("Downloading FTL (Linux)…"); }
                @Override public void onDownloadCompleted(DownloadItem item) { }
                @Override public void onDownloadFailed(DownloadItem item, Throwable error) {
                    Log.e("FTLDroid", "Steam download failed", error);
                    String m = error.getMessage();
                    lastError = m != null ? m : error.toString();
                }
                @Override public void onStatusUpdate(String message) {
                    Log.i("FTLDroid", "download: " + message);
                }
                @Override public void onFileCompleted(int depotId, String fileName, float pct) { l.progress(pct); }
                @Override public void onChunkCompleted(int depotId, float pct, long c, long u) { l.progress(pct); }
                @Override public void onDepotCompleted(int depotId, long c, long u) { }
            });
            AppItem item = new AppItem(FTL_APP_ID,
                    false,                    // installToGameNameDirectory
                    dir.getAbsolutePath(),    // installDirectory
                    "public",                 // branch
                    null,                     // branchPassword
                    false,                    // downloadAllPlatforms
                    "linux",                  // os
                    false,                    // downloadAllArchs
                    "64");                    // osArch
            dd.add(item);
            dd.finishAdding();
            // Wait for completion, but stop as soon as the downloader reports a
            // failure (its completion signal may never fire after one).
            CompletableFuture<Void> done = dd.getCompletion();
            while (true) {
                try {
                    done.get(2, TimeUnit.SECONDS);
                    break;
                } catch (TimeoutException stillRunning) {
                    if (lastError != null) break;
                    if (Thread.currentThread().isInterrupted())
                        throw new InterruptedException("Download cancelled.");
                }
            }
        }
        if (lastError != null) {
            String e = lastError;
            if (e.toLowerCase().contains("not available") || e.toLowerCase().contains("no subscription"))
                throw new Exception("This Steam account doesn't own FTL: Faster Than Light.");
            throw new Exception(e);
        }
    }

    @Override
    public void close() {
        running = false;
        try { user.logOff(); } catch (Exception ignored) { }
        try { client.disconnect(); } catch (Exception ignored) { }
    }

    private static String friendly(EResult r) {
        switch (r) {
            case InvalidPassword: return "Wrong account name or password.";
            case AccessDenied:
            case Expired:
            case Revoked: return "Steam rejected the saved sign-in. Please sign in again.";
            case ServiceUnavailable:
            case TryAnotherCM: return "Steam is unavailable right now. Try again in a minute.";
            case RateLimitExceeded: return "Too many sign-in attempts. Wait a while and try again.";
            default: return "Steam sign-in failed (" + r + ").";
        }
    }
}
