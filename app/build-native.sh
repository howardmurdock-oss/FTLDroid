#!/usr/bin/env bash
# Builds/stages the native libraries into the Gradle project's jniLibs.
set -euo pipefail
SDK=/d/Android/Sdk
TC=$SDK/ndk/28.2.13676358/toolchains/llvm/prebuilt/windows-x86_64/bin
CC=$TC/aarch64-linux-android29-clang.cmd
OUT=/d/FTLDroid/android/app/src/main/jniLibs/arm64-v8a
DBG=/d/FTLDroid/app/build/debug-libs
mkdir -p "$OUT" "$DBG"
cd /d/FTLDroid/app/jni
"$CC" -shared -fPIC -O2 -g -fvisibility=hidden -Wall -Wextra -Wno-unused-parameter \
    -o "$DBG/libftlcore.so" ftl_x11.c ftl_glx.c ftl_alsa.c ftl_stubs.c ftl_host.c \
    -L/d/FTLDroid/src/gl4es/lib -lgl4es -lEGL -landroid -llog -laaudio \
    -Wl,-soname,libftlcore.so -Wl,--no-undefined
"$CC" -shared -fPIC -O2 -Wall -o "$DBG/libftlutil.so" ftl_util.c -Wl,-soname,libftlutil.so
for f in libftlcore.so libftlutil.so; do "$TC/llvm-strip.exe" --strip-debug -o "$OUT/$f" "$DBG/$f"; done
"$TC/llvm-strip.exe" --strip-debug -o "$OUT/libbox64.so" /d/FTLDroid/build/box64-shared/libbox64.so
"$TC/llvm-strip.exe" --strip-debug -o "$OUT/libgl4es.so" /d/FTLDroid/src/gl4es/lib/libgl4es.so
ls -la "$OUT"
