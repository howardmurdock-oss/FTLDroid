package com.ftldroid.launcher;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.pm.ApplicationInfo;
import android.graphics.Point;
import android.os.Bundle;
import android.os.SystemClock;
import android.os.Looper;
import android.os.Handler;
import android.system.Os;
import android.util.Log;
import android.view.Gravity;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.PointerIcon;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.view.View;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.view.WindowManager;
import android.widget.FrameLayout;
import android.widget.TextView;
import android.widget.LinearLayout;
import android.view.ViewConfiguration;
import android.view.HapticFeedbackConstants;
import android.view.KeyCharacterMap;
import android.text.InputType;
import android.view.inputmethod.BaseInputConnection;
import android.view.inputmethod.EditorInfo;
import android.view.inputmethod.InputConnection;
import android.view.inputmethod.InputMethodManager;
import android.util.TypedValue;
import android.graphics.drawable.GradientDrawable;

import java.io.File;
import java.io.IOException;
import java.nio.file.Files;
import java.nio.file.StandardCopyOption;
import java.util.ArrayList;
import java.util.List;

/**
 * Hosts FTL's Linux build, run by Box64 inside this process.
 *
 * Game files are not bundled: they are copied from the user's own install
 * into Android/data/com.ftldroid.launcher/files/import/ and prepared on launch.
 */
public class GameActivity extends Activity implements SurfaceHolder.Callback {
    private static final String TAG = "FTLDroid";

    /** Linux library names Box64 opens; all are served by libftlcore.so. */
    private static final String[] SHIM_NAMES = {
        "libX11.so.6", "libxcb.so.1", "libXau.so.6", "libXdmcp.so.6",
        "libGL.so.1", "libasound.so.2", "libSDL2-2.0.so.0",
    };


    private static GameActivity sInstance;

    private FrameLayout mRoot;
    private SurfaceView mSurfaceView;
    private int mGameW = 1280, mGameH = 720;
    private boolean mStarted;

    static {
        System.loadLibrary("ftlcore");
    }

    // --------------------------------------------------------------- natives
    private static native void nativeSetSurface(Object surface, int screenW, int screenH);
    private static native void nativeSurfaceDestroyed();
    private static native int nativeStart(String box64Path, String[] argv, String[] env, String logPath);
    private static native void nativeMotion(int x, int y);
    private static native void nativeButton(int button, boolean down, int x, int y);
    private static native boolean nativeKey(int androidKeyCode, boolean down);
    private static native void nativeFocus(boolean focused);
    private static native void nativeSetCursorHidden(boolean hidden);
    private static native void nativeClose();

    // ------------------------------------------------------------- lifecycle
    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        sInstance = this;
        mTouchSlop = ViewConfiguration.get(this).getScaledTouchSlop() * 1.5f;
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        // Lay the game out under the system bars, so Android's bars (shown with the
        // on-screen keyboard, or by a swipe) overlap the game instead of shrinking it
        if (android.os.Build.VERSION.SDK_INT >= 30) getWindow().setDecorFitsSystemWindows(false);

        mRoot = new FrameLayout(this);
        mRoot.setBackgroundColor(0xff000000);
        mSurfaceView = new SurfaceView(this);
        mSurfaceView.getHolder().addCallback(this);
        mSurfaceView.setOnTouchListener(this::onSurfaceTouch);
        mSurfaceView.setOnGenericMotionListener(this::onSurfaceGenericMotion);
        // FTL draws its own cursor; hide Android's mouse pointer over the game
        mSurfaceView.setPointerIcon(PointerIcon.getSystemIcon(this, PointerIcon.TYPE_NULL));
        mRoot.addView(mSurfaceView, new FrameLayout.LayoutParams(
                FrameLayout.LayoutParams.MATCH_PARENT, FrameLayout.LayoutParams.MATCH_PARENT,
                Gravity.CENTER));
        mRoot.addOnLayoutChangeListener((v, l, t, r, b, ol, ot, or, ob) -> layoutSurface());
        mButtonBar = buildButtonBar();
        mRoot.addView(mButtonBar, new FrameLayout.LayoutParams(
                FrameLayout.LayoutParams.WRAP_CONTENT, FrameLayout.LayoutParams.WRAP_CONTENT,
                Gravity.BOTTOM | Gravity.START));
        setContentView(mRoot);
        mRoot.setOnApplyWindowInsetsListener((v, insets) -> {
            onImeInsets(insets);
            return insets;
        });
        hideSystemBars();

        new Thread(this::prepareAndStart, "ftl-prepare").start();
    }

    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        if (hasFocus) hideSystemBars();
        if (mStarted) nativeFocus(hasFocus);
    }

    // ------------------------------------------------------ on-screen keys
    private LinearLayout mButtonBar;

    private TextView mModeButton;

    /** Esc, Pause (Space) and the touch/trackpad toggle; placed by placeButtonBar(). */
    private LinearLayout buildButtonBar() {
        mTrackpad = getSharedPreferences("input", MODE_PRIVATE).getBoolean("trackpad", false);
        mTapMovesCrew = getSharedPreferences("input", MODE_PRIVATE).getBoolean("tap_moves_crew", true);
        LinearLayout bar = new LinearLayout(this);
        bar.setOrientation(LinearLayout.HORIZONTAL);
        bar.addView(makeKeyButton("Esc", KeyEvent.KEYCODE_ESCAPE));
        bar.addView(makeKeyButton("Pause", KeyEvent.KEYCODE_SPACE));
        mModeButton = (TextView) makeKeyButton(modeLabel(), 0);
        mModeButton.setOnTouchListener(null);
        mModeButton.setOnClickListener(v -> {
            v.performHapticFeedback(HapticFeedbackConstants.VIRTUAL_KEY);
            mTrackpad = !mTrackpad;
            getSharedPreferences("input", MODE_PRIVATE).edit().putBoolean("trackpad", mTrackpad).apply();
            mModeButton.setText(modeLabel());
            if (mStarted) setCursorHidden(!mTrackpad);
        });
        bar.addView(mModeButton);
        if (getSharedPreferences("input", MODE_PRIVATE).getBoolean("console_button", false)) {
            TextView console = (TextView) makeKeyButton("Console", 0);
            console.setOnTouchListener(null);
            console.setOnClickListener(v -> {
                if (!mStarted) return;
                v.performHapticFeedback(HapticFeedbackConstants.VIRTUAL_KEY);
                toggleConsole();
            });
            bar.addView(console);
        }
        return bar;
    }

    // ------------------------------------------------------------- console
    /** True while the Console button has the console and the on-screen keyboard open. */
    private boolean mConsoleOpen;
    private View mKeyboardTarget;

    /**
     * An invisible view the on-screen keyboard types into. TYPE_NULL makes the
     * keyboard send plain key events, which dispatchKeyEvent passes to the game.
     */
    private View keyboardTarget() {
        if (mKeyboardTarget == null) {
            mKeyboardTarget = new View(this) {
                @Override public boolean onCheckIsTextEditor() { return true; }
                @Override public InputConnection onCreateInputConnection(EditorInfo info) {
                    info.inputType = InputType.TYPE_NULL;
                    info.imeOptions = EditorInfo.IME_FLAG_NO_FULLSCREEN | EditorInfo.IME_FLAG_NO_EXTRACT_UI;
                    return new BaseInputConnection(this, false);
                }
            };
            mKeyboardTarget.setFocusable(true);
            mKeyboardTarget.setFocusableInTouchMode(true);
            mRoot.addView(mKeyboardTarget, new FrameLayout.LayoutParams(1, 1));
        }
        return mKeyboardTarget;
    }

    /** Opens the console (FTL's backslash key) with the keyboard, or closes both (Esc). */
    private void toggleConsole() {
        View target = keyboardTarget();
        if (!mConsoleOpen) {
            tapKey(KeyEvent.KEYCODE_BACKSLASH);
            mConsoleOpen = true;
            target.requestFocus();
            getSystemService(InputMethodManager.class).showSoftInput(target, 0);
        } else {
            tapKey(KeyEvent.KEYCODE_ESCAPE);
            closeConsoleKeyboard();
        }
    }

    private void closeConsoleKeyboard() {
        mConsoleOpen = false;
        if (mKeyboardTarget != null) {
            getSystemService(InputMethodManager.class)
                    .hideSoftInputFromWindow(mKeyboardTarget.getWindowToken(), 0);
            mKeyboardTarget.clearFocus();
        }
        hideSystemBars();
    }

    private boolean mImeVisible;

    /**
     * Keeps the buttons usable above the on-screen keyboard, and closes the console
     * when the keyboard is closed some other way (its own hide key, Back).
     */
    private void onImeInsets(WindowInsets insets) {
        boolean visible = insets.isVisible(WindowInsets.Type.ime());
        int imeHeight = insets.getInsets(WindowInsets.Type.ime()).bottom;
        FrameLayout.LayoutParams lp = (FrameLayout.LayoutParams) mButtonBar.getLayoutParams();
        int margin = visible ? imeHeight : 0;
        if (lp.bottomMargin != margin) {
            lp.bottomMargin = margin;
            mButtonBar.setLayoutParams(lp);
        }
        if (mImeVisible && !visible && mConsoleOpen) {
            tapKey(KeyEvent.KEYCODE_ESCAPE);
            closeConsoleKeyboard();
        }
        mImeVisible = visible;
    }

    private void tapKey(int keyCode) {
        nativeKey(keyCode, true);
        nativeKey(keyCode, false);
    }

    private boolean mCompactButtons;

    private String modeLabel() {
        if (mCompactButtons) return mTrackpad ? "Pad" : "Touch";
        return mTrackpad ? "Trackpad" : "Touch";
    }

    /**
     * Puts the buttons where they don't cover the game: in the bottom letterbox
     * bar (16:10 tablets), stacked in a side bar (wide phones), or as a small
     * translucent strip in the top-right corner when there is no free space.
     */
    private void placeButtonBar(int pw, int ph, int w, int h) {
        int bottomBar = (ph - h) / 2, sideBar = (pw - w) / 2;
        FrameLayout.LayoutParams lp = (FrameLayout.LayoutParams) mButtonBar.getLayoutParams();

        // 1. a row in the bottom letterbox bar (16:10 tablets)
        styleButtons(false);
        mButtonBar.setOrientation(LinearLayout.HORIZONTAL);
        mButtonBar.measure(View.MeasureSpec.UNSPECIFIED, View.MeasureSpec.UNSPECIFIED);
        if (bottomBar >= mButtonBar.getMeasuredHeight() && mButtonBar.getMeasuredWidth() <= pw) {
            lp.gravity = Gravity.BOTTOM | Gravity.START;
            mButtonBar.setAlpha(1f);
        } else {
            // 2. a compact column in the left bar (wide phones)
            styleButtons(true);
            mButtonBar.setOrientation(LinearLayout.VERTICAL);
            mButtonBar.measure(View.MeasureSpec.UNSPECIFIED, View.MeasureSpec.UNSPECIFIED);
            if (sideBar >= mButtonBar.getMeasuredWidth() && ph >= mButtonBar.getMeasuredHeight()) {
                lp.gravity = Gravity.CENTER_VERTICAL | Gravity.START;
                mButtonBar.setAlpha(1f);
            } else {
                // 3. no free space: a small translucent strip, top-right
                mButtonBar.setOrientation(LinearLayout.HORIZONTAL);
                lp.gravity = Gravity.TOP | Gravity.END;
                mButtonBar.setAlpha(0.6f);
            }
        }
        mButtonBar.setLayoutParams(lp);
    }

    /** Full labels for the bottom bar; short labels and tight padding for a side column. */
    private void styleButtons(boolean compact) {
        mCompactButtons = compact;
        for (int i = 0; i < mButtonBar.getChildCount(); i++) {
            TextView b = (TextView) mButtonBar.getChildAt(i);
            int padH = compact ? dp(8) : dp(14), padV = compact ? dp(8) : dp(4);
            b.setPadding(padH, padV, padH, padV);
            LinearLayout.LayoutParams blp = (LinearLayout.LayoutParams) b.getLayoutParams();
            if (compact) blp.setMargins(dp(4), dp(4), dp(4), dp(4));
            else blp.setMargins(dp(6), dp(2), dp(2), dp(2));
            b.setLayoutParams(blp);
        }
        mModeButton.setText(modeLabel());
    }

    private View makeKeyButton(String label, int keyCode) {
        TextView b = new TextView(this);
        b.setText(label);
        b.setTextColor(0xccffffff);
        b.setTextSize(TypedValue.COMPLEX_UNIT_DIP, 14);
        b.setGravity(Gravity.CENTER);
        int padH = dp(14), padV = dp(4);
        b.setPadding(padH, padV, padH, padV);
        GradientDrawable bg = new GradientDrawable();
        bg.setColor(0x55303a48);
        bg.setStroke(dp(1), 0x88ffffff);
        bg.setCornerRadius(dp(6));
        b.setBackground(bg);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.WRAP_CONTENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        lp.setMargins(dp(6), dp(2), dp(2), dp(2));
        b.setLayoutParams(lp);
        b.setOnTouchListener((v, e) -> {
            if (!mStarted) return true;
            if (keyCode == 0) return false;
            if (e.getActionMasked() == MotionEvent.ACTION_DOWN) {
                v.setAlpha(0.6f);
                v.performHapticFeedback(HapticFeedbackConstants.VIRTUAL_KEY);
                nativeKey(keyCode, true);
            } else if (e.getActionMasked() == MotionEvent.ACTION_UP
                    || e.getActionMasked() == MotionEvent.ACTION_CANCEL) {
                v.setAlpha(1f);
                nativeKey(keyCode, false);
                if (keyCode == KeyEvent.KEYCODE_ESCAPE && mConsoleOpen) closeConsoleKeyboard();
            }
            return true;
        });
        return b;
    }

    private int dp(float v) {
        return Math.round(TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_DIP, v,
                getResources().getDisplayMetrics()));
    }

    private void hideSystemBars() {
        WindowInsetsController c = getWindow().getInsetsController();
        if (c != null) {
            c.hide(WindowInsets.Type.systemBars());
            c.setSystemBarsBehavior(WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
        }
    }

    // ------------------------------------------------------------ game setup
    private void prepareAndStart() {
        try {
            GameInstaller installer = new GameInstaller(this);
            File gameDir = installer.gameDir;
            File homeDir = new File(getFilesDir(), "home");
            File mapDir = new File(getFilesDir(), "libmap");
            File logDir = getExternalFilesDir("logs");
            File debugDir = getExternalFilesDir("debug");
            homeDir.mkdirs();
            // FTL saves to $XDG_DATA_HOME/FasterThanLight and won't create parents
            File saveDir = new File(homeDir, ".local/share/FasterThanLight");
            saveDir.mkdirs();
            // Hyperspace leaves <prefix>crash.flag when the game doesn't exit
            // cleanly - on Android, whenever the app is swiped away - and then
            // shows a crash-report prompt that can't work here. Crash dumps
            // themselves are still kept in bugreports/.
            File[] flags = saveDir.listFiles((d, n) -> n.endsWith("crash.flag"));
            if (flags != null) for (File f : flags) {
                Log.i(TAG, "previous session ended without a clean exit (" + f.getName() + ")");
                f.delete();
            }

            if (!installer.isInstalled()) {
                showMessage("FTL isn't installed", "Go back and install FTL from Steam or your own files first.");
                return;
            }
            String hyperspace = installer.hyperspace();

            ApplicationInfo ai = getApplicationInfo();
            File core = new File(ai.nativeLibraryDir, "libftlcore.so");
            mapDir.mkdirs();
            for (String name : SHIM_NAMES) relink(core, new File(mapDir, name));

            String box64 = new File(ai.nativeLibraryDir, "libbox64.so").getAbsolutePath();
            String gamePath = gameDir.getAbsolutePath();
            String[] argv = { box64, new File(gameDir, "FTL.amd64").getAbsolutePath() };

            List<String> env = new ArrayList<>();
            env.add("HOME=" + homeDir.getAbsolutePath());
            env.add("XDG_DATA_HOME=" + new File(homeDir, ".local/share").getAbsolutePath());
            env.add("TMPDIR=" + getCacheDir().getAbsolutePath());
            env.add("DISPLAY=:0");
            env.add("LANG=C");
            env.add("BOX64_ANDROID_LIBMAP=" + mapDir.getAbsolutePath());
            env.add("BOX64_LD_LIBRARY_PATH=" + gamePath + ":" + gamePath + "/amd64:" + gamePath + "/x86_64");
            // Save slots (app/saves), if turned on in the launcher. It reads the game's symbol
            // table from FTLDROID_FTL_EXE. A failure here only costs the save slots, so the game
            // still starts. Turning them off leaves the saved slots on disk.
            String saves = null;
            if (getSharedPreferences("input", MODE_PRIVATE).getBoolean("save_slots", false)) {
                try {
                    saves = installer.installSavesPlugin();
                } catch (IOException e) {
                    Log.w(TAG, "save slots unavailable", e);
                }
            }
            List<String> preload = new ArrayList<>();
            if (hyperspace != null) preload.add(gamePath + "/" + hyperspace);
            if (saves != null) preload.add(saves);
            if (!preload.isEmpty()) env.add("BOX64_LD_PRELOAD=" + String.join(":", preload));
            env.add("FTLDROID_FTL_EXE=" + new File(gameDir, "FTL.amd64").getAbsolutePath());
            env.add("BOX64_LOG=0");
            env.add("LIBGL_ES=2");
            env.add("LIBGL_GL=21");
            env.add("FTL_TRACE=0");
            // persistent translation cache: later launches skip most recompilation
            File cacheDir = new File(getFilesDir(), "dynacache");
            cacheDir.mkdirs();
            env.add("BOX64_DYNACACHE=1");
            env.add("BOX64_DYNACACHE_FOLDER=" + cacheDir.getAbsolutePath());
            env.add("FTL_CWD=" + gamePath);
            // Optional overrides for testing: Android/data/<app>/files/debug/env.txt,
            // one KEY=VALUE per line (e.g. BOX64_LOG=1)
            File envFile = new File(debugDir, "env.txt");
            if (envFile.canRead()) {
                for (String line : Files.readAllLines(envFile.toPath())) {
                    line = line.trim();
                    if (!line.isEmpty() && !line.startsWith("#") && line.contains("=")) env.add(line);
                }
            }

            // keep the previous run's log (e.g. after a crash) as box64.prev.log
            File logFile = new File(logDir, "box64.log");
            if (logFile.exists()) {
                File prev = new File(logDir, "box64.prev.log");
                prev.delete();
                logFile.renameTo(prev);
            }
            String log = logFile.getAbsolutePath();
            int r = nativeStart(box64, argv, env.toArray(new String[0]), log);
            mStarted = r == 0;
            Log.i(TAG, "nativeStart -> " + r + ", log " + log);
        } catch (Exception e) {
            Log.e(TAG, "startup failed", e);
            showMessage("Startup failed", String.valueOf(e));
        }
    }

    private static void relink(File target, File link) throws Exception {
        if (link.exists() || Files.isSymbolicLink(link.toPath())) link.delete();
        Os.symlink(target.getAbsolutePath(), link.getAbsolutePath());
    }

    // --------------------------------------------------------------- surface
    @Override public void surfaceCreated(SurfaceHolder holder) {}

    @Override
    public void surfaceChanged(SurfaceHolder holder, int format, int w, int h) {
        Point size = new Point();
        getDisplay().getRealSize(size);
        nativeSetSurface(holder.getSurface(), Math.max(size.x, size.y), Math.min(size.x, size.y));
    }

    @Override
    public void surfaceDestroyed(SurfaceHolder holder) {
        nativeSurfaceDestroyed();
    }

    /** Called by the game thread when the X window changes size. */
    static void onGameResize(int w, int h) {
        GameActivity a = sInstance;
        if (a == null || w <= 0 || h <= 0) return;
        a.runOnUiThread(() -> {
            a.mGameW = w;
            a.mGameH = h;
            a.layoutSurface();
        });
    }

    /** Letterbox the surface at the game's aspect ratio; the compositor scales it. */
    private void layoutSurface() {
        int pw = mRoot.getWidth(), ph = mRoot.getHeight();
        if (pw == 0 || ph == 0) return;
        float scale = Math.min(pw / (float) mGameW, ph / (float) mGameH);
        int w = Math.round(mGameW * scale), h = Math.round(mGameH * scale);
        FrameLayout.LayoutParams lp = (FrameLayout.LayoutParams) mSurfaceView.getLayoutParams();
        if (lp.width != w || lp.height != h) {
            lp.width = w;
            lp.height = h;
            lp.gravity = Gravity.CENTER;
            mSurfaceView.setLayoutParams(lp);
            setZoom(1f, 0f, 0f);
        }
        placeButtonBar(pw, ph, w, h);
    }

    // ----------------------------------------------------------------- input
    private int gx(View v, float x) { return Math.round(x * mGameW / Math.max(1, v.getWidth())); }
    private int gy(View v, float y) { return Math.round(y * mGameH / Math.max(1, v.getHeight())); }

    private boolean onSurfaceTouch(View v, MotionEvent e) {
        if (!mStarted) return true;
        if (e.isFromSource(InputDevice.SOURCE_MOUSE)) return onMouse(v, e);
        int action = e.getActionMasked();
        if (action == MotionEvent.ACTION_DOWN) setCursorHidden(!mTrackpad);

        // two fingers: pinch-zoom / pan (a quick still two-finger tap is a right-click)
        if (action == MotionEvent.ACTION_POINTER_DOWN && e.getPointerCount() == 2) {
            mInputHandler.removeCallbacks(mLongPress);
            if (mTouchState == TOUCH_DRAGGING) {
                final int rx = mLastX, ry = mLastY;
                schedule(() -> nativeButton(1, false, rx, ry), INPUT_GAP_MS);
            }
            mTwoFingerTap = mTouchState == TOUCH_PENDING;
            mTouchState = TOUCH_ZOOM;
            beginPinch(e);
            return true;
        }
        if (mTouchState == TOUCH_ZOOM) {
            if (action == MotionEvent.ACTION_MOVE && e.getPointerCount() >= 2) updatePinch(e);
            if (action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_CANCEL) {
                if (mZoom < 1.08f) setZoom(1f, 0f, 0f);
                if (mTwoFingerTap && action == MotionEvent.ACTION_UP
                        && SystemClock.uptimeMillis() - mDownTime < 350) {
                    if (mTrackpad) rightClick(mCurX, mCurY); else rightClick(mDownX, mDownY);
                }
                mTouchState = TOUCH_NONE;
            }
            return true;
        }
        return mTrackpad ? onTrackpadTouch(v, e) : onDirectTouch(v, e);
    }

    /** Direct touch: the finger is the cursor. Tap = click, hold = right-click, drag = left-drag. */
    private boolean onDirectTouch(View v, MotionEvent e) {
        final int x = gx(v, e.getX(0)), y = gy(v, e.getY(0));
        mLastX = x;
        mLastY = y;
        switch (e.getActionMasked()) {
            case MotionEvent.ACTION_DOWN:
                // Hover immediately; what the touch becomes is decided next.
                mTouchState = TOUCH_PENDING;
                mDownTime = SystemClock.uptimeMillis();
                mDownRawX = e.getRawX();
                mDownRawY = e.getRawY();
                mDownX = x;
                mDownY = y;
                schedule(() -> nativeMotion(x, y), 0);
                mInputHandler.postDelayed(mLongPress, LONG_PRESS_MS);
                break;
            case MotionEvent.ACTION_MOVE:
                if (mTouchState == TOUCH_PENDING && movedPastSlop(e)) {
                    // finger moved: a left-drag starting where it went down
                    mInputHandler.removeCallbacks(mLongPress);
                    mTouchState = TOUCH_DRAGGING;
                    final int sx = mDownX, sy = mDownY;
                    schedule(() -> nativeButton(1, true, sx, sy), INPUT_GAP_MS);
                }
                if (mTouchState == TOUCH_DRAGGING) schedule(() -> nativeMotion(x, y), 0);
                break;
            case MotionEvent.ACTION_UP:
            case MotionEvent.ACTION_CANCEL:
                mInputHandler.removeCallbacks(mLongPress);
                if (mTouchState == TOUCH_PENDING && e.getActionMasked() == MotionEvent.ACTION_UP) {
                    tapClick(mDownX, mDownY);
                } else if (mTouchState == TOUCH_DRAGGING) {
                    schedule(() -> nativeMotion(x, y), 0);
                    schedule(() -> nativeButton(1, false, x, y), INPUT_GAP_MS);
                }
                mTouchState = TOUCH_NONE;
                break;
        }
        return true;
    }

    /**
     * Trackpad: the finger moves the cursor relatively. Tap = click at the
     * cursor, hold = right-click, double-tap and drag = left-drag.
     */
    private boolean onTrackpadTouch(View v, MotionEvent e) {
        switch (e.getActionMasked()) {
            case MotionEvent.ACTION_DOWN: {
                long now = SystemClock.uptimeMillis();
                boolean doubleTap = now - mLastTapUp < DOUBLE_TAP_MS;
                mTouchState = doubleTap ? TOUCH_DRAG_ARMED : TOUCH_PENDING;
                mDownTime = now;
                mDownRawX = mPrevRawX = e.getRawX();
                mDownRawY = mPrevRawY = e.getRawY();
                if (!doubleTap) mInputHandler.postDelayed(mLongPress, LONG_PRESS_MS);
                break;
            }
            case MotionEvent.ACTION_MOVE: {
                // screen pixels -> game pixels, independent of zoom and screen size
                float perPx = mGameW / (mSurfaceView.getWidth() * mZoom) * TRACKPAD_SPEED;
                mCurX = clamp(Math.round(mCurX + (e.getRawX() - mPrevRawX) * perPx), 0, mGameW - 1);
                mCurY = clamp(Math.round(mCurY + (e.getRawY() - mPrevRawY) * perPx), 0, mGameH - 1);
                mPrevRawX = e.getRawX();
                mPrevRawY = e.getRawY();
                final int cx = mCurX, cy = mCurY;
                if ((mTouchState == TOUCH_PENDING || mTouchState == TOUCH_DRAG_ARMED) && movedPastSlop(e)) {
                    mInputHandler.removeCallbacks(mLongPress);
                    if (mTouchState == TOUCH_DRAG_ARMED) {
                        mTouchState = TOUCH_DRAGGING;
                        schedule(() -> nativeButton(1, true, cx, cy), INPUT_GAP_MS);
                    } else {
                        mTouchState = TOUCH_MOVING;
                    }
                }
                schedule(() -> nativeMotion(cx, cy), 0);
                break;
            }
            case MotionEvent.ACTION_UP:
            case MotionEvent.ACTION_CANCEL: {
                mInputHandler.removeCallbacks(mLongPress);
                final int cx = mCurX, cy = mCurY;
                boolean up = e.getActionMasked() == MotionEvent.ACTION_UP;
                if (up && (mTouchState == TOUCH_PENDING || mTouchState == TOUCH_DRAG_ARMED)) {
                    tapClick(cx, cy);
                    mLastTapUp = mTouchState == TOUCH_PENDING ? SystemClock.uptimeMillis() : 0;
                } else if (mTouchState == TOUCH_DRAGGING) {
                    schedule(() -> nativeButton(1, false, cx, cy), INPUT_GAP_MS);
                }
                mTouchState = TOUCH_NONE;
                break;
            }
        }
        return true;
    }

    /**
     * A finger tap: a left click, marked first with F15 when "tap a room to
     * move crew" is on, so FTLDroid's Hyperspace script can tell it from a
     * mouse click and turn it into a move order where that fits.
     */
    private void tapClick(int x, int y) {
        if (mTapMovesCrew) {
            schedule(() -> nativeKey(FTL_KEY_TAP_MARK, true), INPUT_GAP_MS);
            schedule(() -> nativeKey(FTL_KEY_TAP_MARK, false), 0);
        }
        schedule(() -> nativeButton(1, true, x, y), INPUT_GAP_MS);
        schedule(() -> nativeButton(1, false, x, y), INPUT_GAP_MS);
    }

    /** Private key code the shim maps to F15 (see ftl_x11.c). */
    private static final int FTL_KEY_TAP_MARK = 0x10000;
    private boolean mTapMovesCrew;

    private boolean movedPastSlop(MotionEvent e) {
        float dx = e.getRawX() - mDownRawX, dy = e.getRawY() - mDownRawY;
        return dx * dx + dy * dy > mTouchSlop * mTouchSlop;
    }

    private static int clamp(int v, int lo, int hi) { return Math.max(lo, Math.min(hi, v)); }

    private static final int TOUCH_NONE = 0, TOUCH_PENDING = 1, TOUCH_DRAGGING = 2, TOUCH_DONE = 3,
            TOUCH_ZOOM = 4, TOUCH_MOVING = 5, TOUCH_DRAG_ARMED = 6;
    private static final long LONG_PRESS_MS = 400;
    private static final long DOUBLE_TAP_MS = 300;
    private static final float TRACKPAD_SPEED = 1.6f;
    private int mTouchState = TOUCH_NONE;
    private float mDownRawX, mDownRawY, mPrevRawX, mPrevRawY;
    private int mDownX, mDownY, mLastX, mLastY;
    private long mDownTime, mLastTapUp;
    private boolean mTwoFingerTap;
    private float mTouchSlop = 24;
    private boolean mTrackpad;
    private int mCurX = 640, mCurY = 360;   // trackpad cursor, game coordinates

    /** Held still long enough: right-click (e.g. power a weapon down). */
    private final Runnable mLongPress = () -> {
        if (mTouchState == TOUCH_PENDING) {
            mSurfaceView.performHapticFeedback(HapticFeedbackConstants.LONG_PRESS);
            if (mTrackpad) rightClick(mCurX, mCurY); else rightClick(mDownX, mDownY);
        }
    };

    private void rightClick(int x, int y) {
        mTouchState = mTouchState == TOUCH_ZOOM ? TOUCH_ZOOM : TOUCH_DONE;
        schedule(() -> nativeMotion(x, y), 0);
        schedule(() -> nativeButton(3, true, x, y), INPUT_GAP_MS);
        schedule(() -> nativeButton(3, false, x, y), INPUT_GAP_MS);
    }

    // ------------------------------------------------------------------ zoom
    private float mZoom = 1f, mPanX, mPanY;
    private float mPinchSpan, mPinchZoom, mPinchFocusX, mPinchFocusY, mPinchPanX, mPinchPanY;

    private static float span(MotionEvent e) {
        float dx = e.getRawX(0) - e.getRawX(1), dy = e.getRawY(0) - e.getRawY(1);
        return (float) Math.sqrt(dx * dx + dy * dy);
    }

    private void beginPinch(MotionEvent e) {
        mPinchSpan = Math.max(1f, span(e));
        mPinchZoom = mZoom;
        mPinchFocusX = (e.getRawX(0) + e.getRawX(1)) / 2;
        mPinchFocusY = (e.getRawY(0) + e.getRawY(1)) / 2;
        mPinchPanX = mPanX;
        mPinchPanY = mPanY;
    }

    private void updatePinch(MotionEvent e) {
        float z = Math.max(1f, Math.min(4f, mPinchZoom * span(e) / mPinchSpan));
        float fx = (e.getRawX(0) + e.getRawX(1)) / 2, fy = (e.getRawY(0) + e.getRawY(1)) / 2;
        if (Math.abs(z - mPinchZoom) > 0.03f || Math.hypot(fx - mPinchFocusX, fy - mPinchFocusY) > mTouchSlop)
            mTwoFingerTap = false;
        // keep the content point that was under the fingers under them
        int[] loc = new int[2];
        mRoot.getLocationOnScreen(loc);
        float left = loc[0] + mSurfaceView.getLeft(), top = loc[1] + mSurfaceView.getTop();
        float cx = (mPinchFocusX - left - mPinchPanX) / mPinchZoom;
        float cy = (mPinchFocusY - top - mPinchPanY) / mPinchZoom;
        setZoom(z, fx - left - cx * z, fy - top - cy * z);
    }

    /** Scales the game view around its top-left; the zoomed view always covers its area. */
    private void setZoom(float z, float panX, float panY) {
        int w = mSurfaceView.getWidth(), h = mSurfaceView.getHeight();
        mZoom = z;
        mPanX = Math.max(w - w * z, Math.min(0f, panX));
        mPanY = Math.max(h - h * z, Math.min(0f, panY));
        mSurfaceView.setPivotX(0f);
        mSurfaceView.setPivotY(0f);
        mSurfaceView.setScaleX(z);
        mSurfaceView.setScaleY(z);
        mSurfaceView.setTranslationX(mPanX);
        mSurfaceView.setTranslationY(mPanY);
    }

    private boolean mCursorHidden = true;

    /** FTL's own cursor: hidden while playing by touch, shown for a real mouse. */
    private void setCursorHidden(boolean hidden) {
        if (mCursorHidden == hidden) return;
        mCursorHidden = hidden;
        nativeSetCursorHidden(hidden);
    }

    /** Minimum time between hover, press and release so the game sees each (~3 frames). */
    private static final long INPUT_GAP_MS = 50;
    private final Handler mInputHandler = new Handler(Looper.getMainLooper());
    private long mLastInputTime;

    /** Runs input actions in order, each at least gapMs after the previous one. */
    private void schedule(Runnable r, long gapMs) {
        long now = SystemClock.uptimeMillis();
        long t = Math.max(now, mLastInputTime + gapMs);
        mLastInputTime = t;
        mInputHandler.postAtTime(r, t);
    }

    private boolean onMouse(View v, MotionEvent e) {
        setCursorHidden(false);
        int x = gx(v, e.getX()), y = gy(v, e.getY());
        switch (e.getActionMasked()) {
            case MotionEvent.ACTION_BUTTON_PRESS:
            case MotionEvent.ACTION_BUTTON_RELEASE: {
                int b = e.getActionButton() == MotionEvent.BUTTON_SECONDARY ? 3
                      : e.getActionButton() == MotionEvent.BUTTON_TERTIARY ? 2 : 1;
                nativeButton(b, e.getActionMasked() == MotionEvent.ACTION_BUTTON_PRESS, x, y);
                return true;
            }
            default:
                nativeMotion(x, y);
                return true;
        }
    }

    private boolean onSurfaceGenericMotion(View v, MotionEvent e) {
        if (!mStarted) return false;
        if (e.isFromSource(InputDevice.SOURCE_MOUSE)) setCursorHidden(false);
        int x = gx(v, e.getX()), y = gy(v, e.getY());
        switch (e.getActionMasked()) {
            case MotionEvent.ACTION_HOVER_MOVE:
                nativeMotion(x, y);
                return true;
            case MotionEvent.ACTION_SCROLL: {
                float s = e.getAxisValue(MotionEvent.AXIS_VSCROLL);
                if (s != 0) {
                    int b = s > 0 ? 4 : 5;
                    nativeButton(b, true, x, y);
                    nativeButton(b, false, x, y);
                }
                return true;
            }
        }
        return false;
    }

    @Override
    public boolean dispatchKeyEvent(KeyEvent e) {
        // text the keyboard sends in one piece: replay it as key presses
        if (mStarted && e.getAction() == KeyEvent.ACTION_MULTIPLE
                && e.getKeyCode() == KeyEvent.KEYCODE_UNKNOWN && e.getCharacters() != null) {
            KeyEvent[] keys = KeyCharacterMap.load(KeyCharacterMap.VIRTUAL_KEYBOARD)
                    .getEvents(e.getCharacters().toCharArray());
            if (keys != null) {
                for (KeyEvent k : keys)
                    if (k.getAction() == KeyEvent.ACTION_DOWN || k.getAction() == KeyEvent.ACTION_UP)
                        nativeKey(k.getKeyCode(), k.getAction() == KeyEvent.ACTION_DOWN);
                return true;
            }
        }
        // Esc closes the console, so the keyboard goes with it
        if (mConsoleOpen && e.getKeyCode() == KeyEvent.KEYCODE_ESCAPE && e.getAction() == KeyEvent.ACTION_UP)
            closeConsoleKeyboard();
        if (mStarted && e.getRepeatCount() == 0
                && (e.getAction() == KeyEvent.ACTION_DOWN || e.getAction() == KeyEvent.ACTION_UP)) {
            if (nativeKey(e.getKeyCode(), e.getAction() == KeyEvent.ACTION_DOWN)) return true;
        }
        return super.dispatchKeyEvent(e);
    }

    // ----------------------------------------------------- game -> launcher
    static void onGameMessage(String title, String message) {
        GameActivity a = sInstance;
        if (a != null) a.showMessage(title, message);
    }

    static void onGameExit(int code) {
        Log.i(TAG, "game exited with " + code);
        GameActivity a = sInstance;
        if (a != null) a.runOnUiThread(a::finishAndRemoveTask);
        // The game runs in its own process (":game"); Box64's state can't be
        // reused, so end that process and return to the setup screen.
        System.exit(0);
    }

    private void showMessage(String title, String message) {
        runOnUiThread(() -> new AlertDialog.Builder(this)
                .setTitle(title)
                .setMessage(message)
                .setPositiveButton(android.R.string.ok, null)
                .show());
    }
}
