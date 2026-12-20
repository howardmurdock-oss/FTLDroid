# Shared settings for the build scripts (sourced, not run).
# Override any of these with an environment variable of the same name.

# Repository root (this file is in app/)
FTLDROID_ROOT=${FTLDROID_ROOT:-$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)}
# Android SDK and NDK. On Linux (CI) set FTLDROID_SDK, or ANDROID_HOME is used.
FTLDROID_SDK=${FTLDROID_SDK:-${ANDROID_HOME:-/d/Android/Sdk}}
FTLDROID_NDK=${FTLDROID_NDK:-$FTLDROID_SDK/ndk/28.2.13676358}

case "$(uname -s)" in
    Linux)  NDK_HOST=linux-x86_64;   EXE=;     CMD= ;;
    Darwin) NDK_HOST=darwin-x86_64;  EXE=;     CMD= ;;
    *)      NDK_HOST=windows-x86_64; EXE=.exe; CMD=.cmd ;;
esac
TC=$FTLDROID_NDK/toolchains/llvm/prebuilt/$NDK_HOST/bin
ANDROID_CC=$TC/aarch64-linux-android29-clang$CMD
ANDROID_CXX=$TC/aarch64-linux-android29-clang++$CMD

JNILIBS=$FTLDROID_ROOT/android/app/src/main/jniLibs/arm64-v8a
ASSETS=$FTLDROID_ROOT/android/app/src/main/assets

# Upstream sources (app/fetch-sources.sh clones them into src/ and applies patches/)
BOX64_REPO=https://github.com/ptitSeb/box64.git
BOX64_REV=e9f186d7d55bf3afdc257ddadd513a04674b92bb
GL4ES_REPO=https://github.com/ptitSeb/gl4es.git
GL4ES_REV=806c8089e60c2a266588f2580a4a3d90452c7b6d
FTLMAN_REPO=https://github.com/afishhh/ftlman.git
FTLMAN_REV=13a063adc3081ac187891b5c822f65dead2fa67c
EGUI_REV=f5d9f00117b3f8ff0af59924151fa2b9b584ce7d   # afishhh/egui, used by ftlman
RUST_NIGHTLY=${RUST_NIGHTLY:-nightly-2026-12-17}

# x86-64 runtime for Hyperspace (Debian trixie, gcc-14 14.2.0-19)
DEBIAN_LIBS=(
    "libstdc++6_14.2.0-19_amd64.deb ab1fa05837aa7a92aae748fd07a18a35f7d18bb4a71c4724fe2bbf0e32089de0"
    "libgcc-s1_14.2.0-19_amd64.deb 3c71917b490d1a17aed43196a2787a256ecf060526cdb20216a74bedc061b150"
)

# A path the native Windows tools (cargo, cmake) accept; unchanged elsewhere
native_path() { if command -v cygpath >/dev/null 2>&1; then cygpath -m "$1"; else echo "$1"; fi; }
