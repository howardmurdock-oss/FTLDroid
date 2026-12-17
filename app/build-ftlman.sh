#!/usr/bin/env bash
# Cross-compiles ftlman (GPL-2.0, https://github.com/afishhh/ftlman) for
# Android arm64 and stages it as jniLibs/arm64-v8a/libftlman.so.
#
# Android only lets apps execute files from their native library folder, and
# only lib*.so files are unpacked there - hence the name.
#
# ftlman's egui fork comes from a local copy via [patch] in its Cargo.toml;
# its zip fork from a local bare clone in D:/FTLDroid/deps/git, redirected
# (GIT_CONFIG_*), because fetching them through Cargo was unreliable here.
# Needs the nightly toolchain (ftlman README: silpkg uses unstable features).
set -euo pipefail

NDK=D:/Android/Sdk/ndk/28.2.13676358
TC=$NDK/toolchains/llvm/prebuilt/windows-x86_64/bin
OUT=/d/FTLDroid/android/app/src/main/jniLibs/arm64-v8a
G=D:/FTLDroid/deps/git

export CARGO_NET_GIT_FETCH_WITH_CLI=true
export GIT_CONFIG_COUNT=1
export GIT_CONFIG_KEY_0="url.file:///$G/zip2.git.insteadOf" GIT_CONFIG_VALUE_0="https://github.com/afishhh/zip2"

export CARGO_TARGET_AARCH64_LINUX_ANDROID_LINKER="$TC/aarch64-linux-android29-clang.cmd"
export CC_aarch64_linux_android="$TC/aarch64-linux-android29-clang.cmd"
export CXX_aarch64_linux_android="$TC/aarch64-linux-android29-clang++.cmd"
export AR_aarch64_linux_android="$TC/llvm-ar.exe"
export ANDROID_NDK_HOME="$NDK"

cd /d/FTLDroid/src/ftlman
cargo +nightly build --release --target aarch64-linux-android
mkdir -p "$OUT"
cp target/aarch64-linux-android/release/ftlman "$OUT/libftlman.so"
ls -la "$OUT/libftlman.so"
