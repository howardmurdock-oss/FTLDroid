#!/usr/bin/env bash
# Builds the save-slot plugin, an x86-64 Linux library that Box64 preloads
# into the game, and stages it in the APK's assets (assets/x86_64/).
set -euo pipefail
SDK=/d/Android/Sdk
TC=$SDK/ndk/28.2.13676358/toolchains/llvm/prebuilt/windows-x86_64/bin
SRC=/d/FTLDroid/app/saves
OBJ=/d/FTLDroid/app/build/saves
OUT=/d/FTLDroid/android/app/src/main/assets/x86_64
mkdir -p "$OBJ" "$OUT"
CFLAGS=(--target=x86_64-linux-gnu -O2 -fPIC -ffreestanding -fno-stack-protector
        -fno-builtin -fvisibility=hidden -Wall -Wextra -Wno-unused-parameter)

# stub libc.so.6 to link against (Box64 supplies the real one)
"$TC/clang.exe" "${CFLAGS[@]}" -fvisibility=default -c "$SRC/libc_stub.c" -o "$OBJ/libc_stub.o"
"$TC/ld.lld.exe" -shared -soname libc.so.6 "$OBJ/libc_stub.o" -o "$OBJ/libc.so.6"

"$TC/clang.exe" "${CFLAGS[@]}" -c "$SRC/ftldroid_saves.c" -o "$OBJ/ftldroid_saves.o"
"$TC/ld.lld.exe" -shared -soname libftldroid_saves.so --no-undefined -z now \
    "$OBJ/ftldroid_saves.o" "$OBJ/libc.so.6" -o "$OBJ/libftldroid_saves.so"
"$TC/llvm-strip.exe" --strip-unneeded -o "$OUT/libftldroid_saves.so" "$OBJ/libftldroid_saves.so"
ls -la "$OUT/libftldroid_saves.so"
