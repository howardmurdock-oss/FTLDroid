# FTLDroid

Runs your own copy of **FTL: Faster Than Light** (the Linux x86-64 Steam build,
1.6.13) on Android ARM64. Hyperspace and Multiverse mods are supported. FTLDroid
is not a re-creation of the game: it contains no FTL code or assets. The launcher
downloads the game from your Steam account, or imports files you already have.

## How it works

- **Box64** runs FTL's x86-64 code inside the app process. It is loaded as
  `libbox64.so` and patched to work on Android's libc.
- **libftlcore.so** (`app/jni`) stands in for the Linux libraries FTL expects:
  - an Xlib subset, with touch, mouse and keyboard input;
  - GLX on EGL;
  - ALSA playback on AAudio;
  - SDL2 and xcb stubs;
  - the JNI host that starts the game.
- **gl4es** translates FTL's desktop OpenGL to OpenGL ES 2.
- **ftlman** (GPL-2.0), built as `libftlman.so`, applies mods in the app. That
  means users don't need a pre-modded `ftl.dat`.
- The **launcher** (`android/`) has two parts:
  - Steam sign-in (QR code or password, through JavaSteam), or a folder or zip import.
  - A mod list, with automatic Hyperspace installation.

  The Steam refresh token is stored encrypted with the Android Keystore. The password is never stored.

## Command console

With Hyperspace (Multiverse turns its console on), press backslash (`\`) on a
hardware keyboard during a run to open the command console.

Without a keyboard, turn on **Advanced → Show a Console button in game** in the
launcher. A Console button then appears next to Esc and Pause:

- Tapping it opens the console together with the on-screen keyboard.
- Tapping it again, pressing Esc, or hiding the keyboard closes both.
- While the keyboard is up, the buttons move to sit just above it.

The game is drawn edge to edge, so the keyboard and Android's bars overlap it
instead of shrinking it.

## Tap to move crew

With Hyperspace, tapping a room while crew are selected moves them there, so a
move no longer needs a long press (right-click). The first selected crew member
goes to the square that was tapped, if it's free, and the rest fill the room's
free squares. Selected boarders can be moved around the enemy ship the same way.

Every other tap works as before: tapping a crew member selects them, and doors,
buttons, aiming and open windows are left alone. So are long presses, drags and
mouse clicks.

How it works:

- When the option is on, the launcher sends F15 just before each finger tap.
  The shim maps a private key code to F15 for this.
- A small Hyperspace Lua script, `android/app/src/main/assets/touchmod/`, sees
  the F15 and decides whether the tap should move crew. If so, it gives the
  order with `CrewMember:MoveToRoom`. Hyperspace's Lua can't send a right-click.
- The launcher adds the script whenever it applies mods with Hyperspace.

The option is on by default. Turn it off with **Advanced → Tap a room to move
selected crew** in the launcher. The change applies the next time the game
starts.

## Icon and home-screen shortcut

The app's own icon is an original drawing (`android/app/src/main/res/`). Once the
game files are installed, the launcher offers an "FTL" home-screen shortcut with
the game's real icon, read at runtime from the Linux release's `data/exe_icon.bmp`.
It opens the game directly; if mod changes haven't been applied yet, it opens the
launcher first. Android doesn't let apps change their app-list icon at runtime, so
the shortcut is how the real icon appears. A button under Advanced adds it again.

## Save slots

`app/saves/ftldroid_saves.c` is a small x86-64 library that Box64 preloads into
the game, with or without Hyperspace. It adds 8 save slots that a lost run
doesn't delete. It's off by default; turn it on under **Advanced → Save slots** in
the launcher:

- **Pause menu.** A SAVE/LOAD button between CONTROLS and SAVE+QUIT opens the slot window.
- **Game-over screen.** LOAD GAME, next to STATS, can load a slot after you lose.

The slots are stored in `ftldroid_saves/<save name>/slotN.sav`, inside the
game's save folder. Vanilla and Multiverse each get their own slots.

The new UI uses the game's own TextButton, WindowFrame, ConfirmWindow and font
code, and the pause menu's own background image. So it matches vanilla FTL, and
mods that reskin those, such as Multiverse, reskin it too. Function addresses
come from the game executable's symbol table, so both the 1.6.12 and 1.6.13
builds are supported.

Build it with `bash app/build-saves.sh`. The library goes into the APK's
assets, and the launcher installs it when the game starts.

## Layout

| Path | Contents |
|---|---|
| `app/jni/` | native shims and JNI host (`libftlcore.so`, `libftlutil.so`) |
| `app/build-native.sh` | builds the shims, copies Box64/gl4es into `jniLibs` |
| `app/build-ftlman.sh` | cross-compiles ftlman for `aarch64-linux-android` |
| `app/saves/`, `app/build-saves.sh` | save-slot plugin (x86-64, preloaded into the game) |
| `android/` | Gradle project for the launcher and game activity |
| `patches/` | changes to upstream Box64, gl4es and ftlman |
| `deps/dlmalloc/` | dlmalloc 2.8.6 (public domain), used by the Box64 low heap |
| `deps/stbtest/stbdec.c` | small stb_vorbis test decoder, used to check Box64 against native ARM |

## Upstream projects and patches

Clone each project into `src/` at the commit below, then apply its patch:

| Project | Commit | Patch |
|---|---|---|
| [ptitSeb/box64](https://github.com/ptitSeb/box64) | `e9f186d` | `patches/box64.patch` |
| [ptitSeb/gl4es](https://github.com/ptitSeb/gl4es) | `806c808` | `patches/gl4es.patch` |
| [afishhh/ftlman](https://github.com/afishhh/ftlman) | `13a063a` | `patches/ftlman.patch` |

### `box64.patch`

- **Shared library.** Builds Box64 as `libbox64.so` (`BOX64_ANDROID_SHARED`), with `box64_main` as its entry point.
- **glibc compatibility.** Adds functions Android's libc lacks (`src/android_glibc_compat.c`) and converts `sysconf` names.
- **Startup.** Builds `__libc_start_main` on Android, and uses `getauxval` so CPU features are detected correctly.
- **Library loading.** `BOX64_ANDROID_LIBMAP` loads the wrapped libraries from a directory of symlinks.
- **Crash reports.** Native backtraces work in the signal handler.
- **Low guest heap.** Keeps guest memory below 2 GB, which Hyperspace's code hooks need (`src/android_lowheap.c`).
- **Sorting fix.** The Android fallback for `qsort_r` did not sort correctly, and FTL's music decoder sorts its tables with it, so all music came out distorted. It now uses bionic's `qsort`.
- **Float conversion fix.** In fast-round mode, `CVTTPS2DQ` now returns x86's `0x80000000` for values that are out of range or NaN.

### `gl4es.patch`

Builds the library as `libgl4es.so`.

### `ftlman.patch`

- Adds an empty `android_main`, so ftlman builds for Android.
- Points egui at a local copy of the source.

## Building

Release APKs are built by GitHub Actions (`.github/workflows/release.yml`):
pushing a tag such as `v0.3.0` builds everything from source and attaches the
APK to a GitHub release. To build it yourself:

Requirements:
- Android SDK, with NDK 28.2 and CMake 3.31 (Ninja comes with it);
- JDK 24 and Gradle 9.9;
- Rust nightly (`nightly-2026-12-17`), with the `aarch64-linux-android` target, for ftlman;
- bash, git, curl, and `ar` and `tar` (Linux, or Git Bash on Windows).

`app/env.sh` holds the paths and pinned versions. Set `FTLDROID_SDK` to your
Android SDK if it isn't `ANDROID_HOME` (on Windows the default is `D:/Android/Sdk`).

1. `bash app/build-all.sh`. This runs, in order:
   - `fetch-sources.sh`: clones Box64, gl4es and ftlman at pinned commits into
     `src/` and applies `patches/`; downloads ftlman's egui fork and Debian's
     x86-64 `libstdc++6` and `libgcc-s1` (14.2.0-19, checked by SHA-256);
   - `build-upstream.sh`: Box64 (`libbox64.so`) and gl4es, with CMake;
   - `build-native.sh`: the shims, and copies everything into `jniLibs` and `assets`;
   - `build-saves.sh`: the save-slot plugin;
   - `build-ftlman.sh`: ftlman.
2. Create a signing key at `app/debug.keystore` (alias `ftldroid`, password `android`),
   or set `FTLDROID_KEYSTORE`, `FTLDROID_KEYSTORE_PASSWORD`, `FTLDROID_KEY_ALIAS` and
   `FTLDROID_KEY_PASSWORD`.
3. Build the APK: in `android/`, run `gradle assembleDebug` (or `assembleRelease`).

## Licenses

| Component | License |
|---|---|
| Box64 | MIT |
| gl4es | MIT |
| ftlman | GPL-2.0 |
| JavaSteam | MIT |
| dlmalloc | public domain |
| stb_vorbis | public domain |
| Bundled GCC runtime libraries | GPL-3.0 with the GCC Runtime Library Exception |

ftlman is GPL-2.0, so if you share an APK that includes `libftlman.so`, you must also offer ftlman's source code along with `patches/ftlman.patch`. See `android/app/src/main/assets/licenses/THIRD_PARTY_NOTICES.txt`.

FTL: Faster Than Light is © Subset Games. You need your own copy of the game.
