#!/usr/bin/env bash
# Cross-compiles ftlman (GPL-2.0, https://github.com/afishhh/ftlman) for
# Android arm64 and stages it as jniLibs/arm64-v8a/libftlman.so.
#
# Android only lets apps execute files from their native library folder, and
# only lib*.so files are unpacked there - hence the name.
#
# ftlman's egui fork comes from deps/egui-src via [patch] in its Cargo.toml
# (app/fetch-sources.sh). If deps/git/zip2.git exists, its zip fork comes
# from that local bare clone, because fetching it through Cargo was
# unreliable on the Windows build machine.
# Needs Rust nightly (ftlman README: silpkg uses unstable features).
set -euo pipefail
source "$(dirname "$0")/env.sh"

export CARGO_NET_GIT_FETCH_WITH_CLI=true
G=$FTLDROID_ROOT/deps/git
if [ -d "$G/zip2.git" ]; then
    export GIT_CONFIG_COUNT=1
    export GIT_CONFIG_KEY_0="url.file:///$(native_path "$G")/zip2.git.insteadOf"
    export GIT_CONFIG_VALUE_0="https://github.com/afishhh/zip2"
fi

export CARGO_TARGET_AARCH64_LINUX_ANDROID_LINKER=$(native_path "$ANDROID_CC")
export CC_aarch64_linux_android=$(native_path "$ANDROID_CC")
export CXX_aarch64_linux_android=$(native_path "$ANDROID_CXX")
export AR_aarch64_linux_android=$(native_path "$TC/llvm-ar$EXE")
export ANDROID_NDK_HOME=$(native_path "$FTLDROID_NDK")

cd "$FTLDROID_ROOT/src/ftlman"
cargo "+$RUST_NIGHTLY" build --release --target aarch64-linux-android
mkdir -p "$JNILIBS"
cp target/aarch64-linux-android/release/ftlman "$JNILIBS/libftlman.so"
ls -la "$JNILIBS/libftlman.so"
