#!/usr/bin/env bash
# Builds the native shims and stages them, Box64, gl4es and the x86-64
# runtime libraries into the Gradle project (jniLibs and assets).
# Needs app/build-upstream.sh to have run first.
set -euo pipefail
source "$(dirname "$0")/env.sh"
R=$FTLDROID_ROOT
DBG=$R/app/build/debug-libs
mkdir -p "$JNILIBS" "$DBG" "$ASSETS/x86_64"
cd "$R/app/jni"
"$ANDROID_CC" -shared -fPIC -O2 -g -fvisibility=hidden -Wall -Wextra -Wno-unused-parameter \
    -o "$DBG/libftlcore.so" ftl_x11.c ftl_glx.c ftl_alsa.c ftl_stubs.c ftl_host.c \
    -L"$R/src/gl4es/lib" -lgl4es -lEGL -landroid -llog -laaudio \
    -Wl,-soname,libftlcore.so -Wl,--no-undefined
"$ANDROID_CC" -shared -fPIC -O2 -Wall -o "$DBG/libftlutil.so" ftl_util.c -Wl,-soname,libftlutil.so
for f in libftlcore.so libftlutil.so; do "$TC/llvm-strip$EXE" --strip-debug -o "$JNILIBS/$f" "$DBG/$f"; done
"$TC/llvm-strip$EXE" --strip-all -o "$JNILIBS/libbox64.so" "$R/build/box64-shared/libbox64.so"
"$TC/llvm-strip$EXE" --strip-debug -o "$JNILIBS/libgl4es.so" "$R/src/gl4es/lib/libgl4es.so"
# x86-64 runtime for Hyperspace (app/fetch-sources.sh)
cp "$R/deps/x86_64-libs/libstdc++.so.6" "$R/deps/x86_64-libs/libgcc_s.so.1" "$ASSETS/x86_64/"
ls -la "$JNILIBS" "$ASSETS/x86_64"
